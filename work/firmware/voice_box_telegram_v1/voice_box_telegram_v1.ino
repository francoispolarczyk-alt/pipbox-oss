#include <Arduino.h>
#include <ESP_I2S.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <Preferences.h>
#include <SD.h>
#include "PipOutbox.h"
#include <SPI.h>
#include <WiFi.h>
#include <esp_system.h>
#include <mbedtls/base64.h>
#include <cstring>
#include <ctime>
#include "PipAudio.h"
#include <esp_heap_caps.h>
#include <atomic>
#include "PipControls.h"
#include "PipQueue.h"
#include "PipChime.h"
#include "PipPoll.h"

// HTTPS and Opus need headroom beyond the default 8 KiB loop stack.
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

// Telegram-only V1. Keep voice_box_v1 as the separate box-to-box version.
// All messages and credentials stay off this source file.
constexpr int BUTTON_PIN = 27;
constexpr int SERVICE_LED_PIN = 13;
constexpr int UNREAD_LED_PIN = 14;
constexpr int RECORDING_LED_PIN = 16;  // RX2 on the adapter
constexpr int SD_CS_PIN = 17;          // TX2 on the adapter
constexpr int SD_SCK_PIN = 18;
constexpr int SD_MISO_PIN = 19;
constexpr int SD_MOSI_PIN = 23;
constexpr int I2S_BCLK_PIN = 26;
constexpr int I2S_WS_PIN = 25;
constexpr int MIC_DATA_PIN = 33;
constexpr int AMP_DATA_PIN = 32;
constexpr uint32_t SAMPLE_RATE = 16000;
constexpr size_t MAX_SAMPLES = SAMPLE_RATE * 30;
constexpr const char *FIRMWARE_VERSION = "telegram-idle-poll-v7-unflashed-2026-09-29";
constexpr unsigned long WIFI_RETRY_MS = 15000;
constexpr unsigned long OUTBOX_MS = 8000;

I2SClass microphone;
I2SClass speaker;
Preferences preferences;
File recordingFile;
int32_t micFrames[256];
int16_t monoFrames[256];
int16_t stereoFrames[512];

String boxRole;
String wifiSsid;
String wifiPassword;
String relayUrl;
String boxToken;
String recordingPath;
String recordingFinalPath;
bool cardReady = false;
std::atomic<bool> serviceReady{false};
std::atomic<bool> unreadPending{false};
std::atomic<bool> playbackActive{false};
String arrivalIds[30];
String arrivalPaths[30];
size_t arrivalCount = 0;
uint32_t lastChimeAttempt = 0;
std::atomic<bool> inputDown{false};
std::atomic<bool> inputHeld{false};
std::atomic<uint32_t> inputPressId{0};
std::atomic<bool> inputOverflow{false};
QueueHandle_t buttonEvents = nullptr;
uint32_t recordingPressId = 0;
bool controlsReady = false;
bool pendingPlayback = false;
String oldestServerPath;
String pendingDownloadStamp;
String pendingDownloadId;
String lastBoostedDownloadId;
bool recording = false;
bool recordingFailed = false;
bool recordingFull = false;
unsigned int serverUnreadCount = 0;
size_t recordedSamples = 0;
unsigned long lastWifiAttempt = 0;
unsigned long lastPoll = 0;
unsigned long lastActivity = 0;
unsigned long lastOutbox = 0;
unsigned long lastNetworkDiagnostic = 0;

void noteCloudActivity() {
  lastActivity = millis();
  if (lastActivity == 0) lastActivity = 1;
}

bool interactionPending() {
  return inputDown.load() || digitalRead(BUTTON_PIN) == LOW ||
         (buttonEvents && uxQueueMessagesWaiting(buttonEvents) > 0);
}

// A tap should only interrupt preparation when an older note can play now.
bool inboundPreparationInterrupted() {
  return inputHeld.load() || (unreadPending.load() && interactionPending());
}

void inputTask(void *) {
  pip::ButtonInput input;
  pip::UnreadBlink blink;
  TickType_t wake = xTaskGetTickCount();
  for (;;) {
    const uint32_t now = millis();
    const pip::ButtonEvent event = input.sample(digitalRead(BUTTON_PIN) == LOW, now);
    inputPressId.store(input.pressId());
    inputDown.store(input.down());
    inputHeld.store(input.held());
    if (event.action != pip::ButtonAction::None) {
      if (xQueueSend(buttonEvents, &event, 0) != pdTRUE) inputOverflow.store(true);
    }
    digitalWrite(UNREAD_LED_PIN, blink.sample(unreadPending.load(), now, playbackActive.load()) ? HIGH : LOW);
    digitalWrite(SERVICE_LED_PIN, serviceReady.load() ? HIGH :
                 (!wifiSsid.isEmpty() && ((now / 500) % 2)) ? HIGH : LOW);
    vTaskDelayUntil(&wake, pdMS_TO_TICKS(5));
  }
}

class AudioFileIO : public pip::IO {
 public:
  File &file;
  bool interruptible;
  bool holdOnly;
  explicit AudioFileIO(File &value, bool interrupt = false, bool hold = false)
      : file(value), interruptible(interrupt), holdOnly(hold) {}
  bool cancelled() const { return interruptible && (holdOnly ? inboundPreparationInterrupted() : interactionPending()); }
  size_t read(uint8_t *data, size_t n) override { return cancelled() ? 0 : file.read(data, n); }
  size_t write(const uint8_t *data, size_t n) override { return cancelled() ? 0 : file.write(data, n); }
  bool seek(uint32_t offset) override { return file.seek(offset); }
};

class InboxReader {
 public:
  explicit InboxReader(NetworkClientSecure &source) : client(source), started(millis()) {}
  int read() {
    while (millis() - started < 8000) {
      if (client.available() > 0) return client.read();
      if (!client.connected()) { eof = true; return -1; }
      delay(1);
    }
    return -1;
  }
  bool closed() const { return eof; }
 private:
  NetworkClientSecure &client;
  uint32_t started;
  bool eof = false;
};

void codecYield() { delay(1); }

bool convertAudio(const String &input, const String &output, bool encode, bool interruptible = true, bool holdOnly = false) {
  SD.remove(output);
  File source = SD.open(input, FILE_READ);
  File target = SD.open(output, FILE_WRITE);
  if (!source || !target) {
    source.close(); target.close(); SD.remove(output); return false;
  }
  AudioFileIO in(source, interruptible, holdOnly), out(target, interruptible, holdOnly);
  const uint32_t started = millis();
  Serial.printf("Codec %s: free heap %u, largest block %u\n", encode ? "encode" : "decode",
                ESP.getFreeHeap(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
  const bool ok = encode ? pip::encode(in, out, esp_random(), codecYield)
                         : pip::decode(in, out, codecYield);
  source.close(); target.close();
  Serial.printf("Codec %s: %s in %u ms; heap %u\n", encode ? "encode" : "decode",
                ok ? "OK" : (interruptible && interactionPending() ? "DEFERRED FOR BUTTON" : "FAILED"), unsigned(millis()-started), ESP.getFreeHeap());
  if (!ok) SD.remove(output);
  return ok;
}

void keepAmplifierSilent() {
  pinMode(AMP_DATA_PIN, OUTPUT);
  digitalWrite(AMP_DATA_PIN, LOW);
}

void put16(uint8_t *buffer, size_t offset, uint16_t value) {
  buffer[offset] = value & 0xff;
  buffer[offset + 1] = (value >> 8) & 0xff;
}

void put32(uint8_t *buffer, size_t offset, uint32_t value) {
  for (int i = 0; i < 4; ++i) buffer[offset + i] = (value >> (8 * i)) & 0xff;
}

void wavHeader(uint8_t *header, uint32_t dataBytes) {
  memset(header, 0, 44);
  memcpy(header, "RIFF", 4);
  put32(header, 4, 36 + dataBytes);
  memcpy(header + 8, "WAVEfmt ", 8);
  put32(header, 16, 16);
  put16(header, 20, 1);
  put16(header, 22, 1);
  put32(header, 24, SAMPLE_RATE);
  put32(header, 28, SAMPLE_RATE * 2);
  put16(header, 32, 2);
  put16(header, 34, 16);
  memcpy(header + 36, "data", 4);
  put32(header, 40, dataBytes);
}

void codecSelfCheck() {
  if (recording || !cardReady) { Serial.println("CODEC_NOT_READY"); return; }
  SD.remove("/codec-check.wav");
  File f = SD.open("/codec-check.wav", FILE_WRITE);
  if (!f) { Serial.println("CODEC_SD_ERROR"); return; }
  uint8_t h[44]; wavHeader(h, 32000);
  bool ok = f.write(h, 44) == 44;
  for (int i=0; i<16000 && ok; i+=256) {
    const int count = min(256,16000-i);
    for (int j=0; j<count; ++j) monoFrames[j] = ((i+j)/18)%2 ? 2400 : -2400;
    ok = f.write(reinterpret_cast<uint8_t *>(monoFrames),count*2) == size_t(count*2);
  }
  f.close();
  ok = ok && convertAudio("/codec-check.wav","/codec-check.ogg",true,false);
  ok = ok && convertAudio("/codec-check.ogg","/codec-result.wav",false,false);
  f = SD.open("/codec-result.wav", FILE_READ);
  ok = ok && f && f.size()==32044;
  f.close();
  SD.remove("/codec-check.wav"); SD.remove("/codec-check.ogg"); SD.remove("/codec-result.wav");
  Serial.println(ok ? "CODEC_OK" : "CODEC_FAILED");
}

int16_t convertSample(int32_t raw) {
  const int32_t value = raw >> 14;
  if (value > INT16_MAX) return INT16_MAX;
  if (value < INT16_MIN) return INT16_MIN;
  return static_cast<int16_t>(value);
}

bool isHexId(const String &id) {
  if (id.length() != 32) return false;
  for (size_t i = 0; i < id.length(); ++i) {
    const char c = id[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

String newMessageId() {
  char id[33];
  for (int i = 0; i < 4; ++i) {
    const uint32_t random = esp_random();
    snprintf(id + i * 8, 9, "%08x", random);
  }
  id[32] = '\0';
  return String(id);
}

String baseName(const String &path) {
  const int slash = path.lastIndexOf('/');
  return path.substring(slash + 1);
}

String playedMarker(const String &id) {
  return "/p_" + id + ".ack";
}

String firstFileWithPrefix(const String &prefix) {
  if (!cardReady) return "";
  File root = SD.open("/");
  if (!root) return "";
  String chosen;
  File file = root.openNextFile();
  while (file) {
    if (!file.isDirectory()) {
      const String name = baseName(String(file.name()));
      if (name.startsWith(prefix) && name.endsWith(".wav") &&
          (prefix != "i_" || (pip::inboxName(name.c_str(), name.length()) &&
           !SD.exists(playedMarker(name.substring(16, 48))))) &&
          (chosen.isEmpty() || name < baseName(chosen))) {
        chosen = "/" + name;
      }
    }
    file.close();
    file = root.openNextFile();
  }
  root.close();
  return chosen;
}

void updateIndicators() {
  // Only the main task touches SD. The input task animates this cached state.
  const String next = firstFileWithPrefix("i_");
  const bool oldestReady = oldestServerPath.isEmpty() || next <= oldestServerPath;
  unreadPending.store(!next.isEmpty() && oldestReady && validAudioFile(next));
}

bool validAudioFile(const String &path) {
  File file = SD.open(path, FILE_READ);
  uint8_t header[44];
  const bool valid = file && file.read(header, sizeof(header)) == sizeof(header) &&
                     pip::validWav(header, file.size());
  file.close();
  return valid;
}

void printStatus() {
  Serial.printf("STATUS firmware=%s sd=%d wifi=%d relay=%d unread=%u blue=%d button=%d recording=%d heap=%u/%u\n",
    FIRMWARE_VERSION, cardReady, int(WiFi.status()), int(serviceReady.load()),
    serverUnreadCount, int(unreadPending.load()), int(inputDown.load()), recording,
    ESP.getFreeHeap(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
  Serial.printf("STACK minimum_remaining=%u bytes\n", unsigned(uxTaskGetStackHighWaterMark(nullptr)));
  const bool activePoll = pip::inActiveWindow(static_cast<uint32_t>(millis()),
                                               static_cast<uint32_t>(lastActivity));
  Serial.printf("POLL mode=%s interval=%us\n", activePoll ? "active" : "quiet",
                (activePoll ? pip::kActivePollMs : pip::kQuietPollMs) / 1000);
  const String next = firstFileWithPrefix("i_");
  Serial.printf("QUEUE playable=%d waiting_for_download=%d\n", !next.isEmpty(),
    !oldestServerPath.isEmpty() && !SD.exists(oldestServerPath));
}

void loadSettings() {
  preferences.begin("voicebox", true);
  boxRole = preferences.getString("role", "");
  wifiSsid = preferences.getString("ssid", "");
  wifiPassword = preferences.getString("pass", "");
  relayUrl = preferences.getString("url", "");
  boxToken = preferences.getString("token", "");
  preferences.end();
}

String decode64(const String &input) {
  uint8_t output[512];
  size_t length = 0;
  const int status = mbedtls_base64_decode(
      output, sizeof(output) - 1, &length,
      reinterpret_cast<const unsigned char *>(input.c_str()), input.length());
  if (status != 0 || length >= sizeof(output)) return "";
  output[length] = '\0';
  return String(reinterpret_cast<char *>(output));
}

void handleSerialConfiguration() {
  if (!Serial.available()) return;
  String line = Serial.readStringUntil('\n');
  line.trim();
  if (line == "STATUS1") { printStatus(); return; }
  if (line == "PLAY1") { if (!recording) { pendingPlayback = true; lastPoll = 0; } return; }
  if (line == "POLL1") { if (!recording) lastPoll = 0; return; }
  if (line == "CODEC1") { codecSelfCheck(); return; }
  if (line == "CLEAR1") {
    preferences.begin("voicebox", false);
    preferences.clear();
    preferences.end();
    Serial.println("CONFIG_CLEARED");
    delay(100);
    ESP.restart();
  }
  if (!line.startsWith("CFG1\t")) return;
  String fields[6];
  int start = 0;
  for (int i = 0; i < 5; ++i) {
    const int tab = line.indexOf('\t', start);
    if (tab < 0) {
      Serial.println("CONFIG_ERROR: missing field");
      return;
    }
    fields[i] = line.substring(start, tab);
    start = tab + 1;
  }
  fields[5] = line.substring(start);
  const String role = fields[1];
  const String ssid = decode64(fields[2]);
  const String password = decode64(fields[3]);
  String url = decode64(fields[4]);
  const String token = decode64(fields[5]);
  while (url.endsWith("/")) url.remove(url.length() - 1);
  if ((role != "box-a" && role != "box-b") || ssid.isEmpty() ||
      !url.startsWith("https://") || token.length() < 24) {
    Serial.println("CONFIG_ERROR: invalid role, Wi-Fi, URL, or token");
    return;
  }
  preferences.begin("voicebox", false);
  preferences.putString("role", role);
  preferences.putString("ssid", ssid);
  preferences.putString("pass", password);
  preferences.putString("url", url);
  preferences.putString("token", token);
  preferences.end();
  Serial.println("CONFIG_SAVED");
  delay(100);
  ESP.restart();
}

void beginWifi() {
  if (wifiSsid.isEmpty() || boxToken.isEmpty() || relayUrl.isEmpty()) {
    Serial.println("Local audio available; device needs USB configuration");
    return;
  }
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  Serial.println("Wi-Fi connection starting");
  WiFi.begin(wifiSsid.c_str(), wifiPassword.c_str());
  lastWifiAttempt = millis();
  configTime(0, 0, "pool.ntp.org", "time.cloudflare.com");
}

bool timeReady() {
  return time(nullptr) > 1700000000;
}

bool beginHttps(HTTPClient &http, NetworkClientSecure &client,
                const String &url) {
  client.useBuiltinCACertBundle();
  client.setHandshakeTimeout(5);
  if (!http.begin(client, url)) return false;
  http.setReuse(false);
  http.setConnectTimeout(4000);
  http.setTimeout(5000);
  http.addHeader("Authorization", "Bearer " + boxToken);
  return true;
}

bool sendFile(const String &path) {
  const String name = baseName(path);
  if (!name.startsWith("o_") || !name.endsWith(".wav")) return false;
  const String id = name.substring(2, name.length() - 4);
  if (!isHexId(id)) return false;
  const String encoded = "/e_" + id + ".ogg";
  // Encoding completes and releases Opus memory before TLS is opened.
  if (!SD.exists(encoded)) {
    const String part = "/e_" + id + ".part";
    if (!convertAudio(path, part, true)) return false;
    if (!SD.rename(part, encoded)) { SD.remove(part); return false; }
  }
  File file = SD.open(encoded, FILE_READ);
  if (!file) return false;
  NetworkClientSecure client;
  HTTPClient http;
  if (!beginHttps(http, client, relayUrl + "/v1/messages")) {
    file.close(); return false;
  }
  http.addHeader("Content-Type", "audio/ogg");
  http.addHeader("X-Message-Id", id);
  http.addHeader("X-Destination", "telegram");
  const int status = http.sendRequest("POST", &file, file.size());
  http.end(); client.stop(); file.close();
  if (status == 200 || status == 201) {
    SD.remove(path); SD.remove(encoded);
    Serial.println("Message sent as Telegram voice note");
    noteCloudActivity();
    return true;
  }
  Serial.printf("Send pending, HTTP status: %d\n", status);
  return false;
}

void tryOneOutbox() {
  if (!serviceReady || !cardReady) return;
  // Quarantine at most four invalid legacy files per idle pass. A corrupt
  // recording must not permanently block later valid messages.
  for (unsigned attempt=0; attempt<4; ++attempt) {
    const String path = firstFileWithPrefix("o_");
    if (path.isEmpty()) return;
    if (!pipoutbox::validName(path,"o_",".wav") || !pipoutbox::validFile(path)) {
      if (!pipoutbox::quarantine(path)) return;
      continue;
    }
    sendFile(path);
    return;
  }
}


bool downloadMessage(const String &stamp, const String &id) {
  if (stamp.length() != 13 || !isHexId(id)) return false;
  for (size_t i = 0; i < stamp.length(); ++i) {
    if (stamp[i] < '0' || stamp[i] > '9') return false;
  }
  const String target = "/i_" + stamp + "_" + id + ".wav";
  if (SD.exists(target)) {
    if (validAudioFile(target)) return true;
    SD.remove(target);
  }
  const String temp = "/t_" + id + ".wav";
  const String compressed = "/g_" + id + ".ogg";
  SD.remove(temp); SD.remove(compressed);
  bool downloaded = false;
  {
    NetworkClientSecure client;
    HTTPClient http;
    if (!beginHttps(http, client, relayUrl + "/v1/messages/" + id + "/audio")) {
      Serial.println("Inbox audio: HTTPS setup failed");
      return false;
    }
    const char *keys[] = {"Content-Type"}; http.collectHeaders(keys, 1);
    const int status = http.GET();
    const int expected = http.getSize();
    const String contentType = http.header("Content-Type");
    if (status != 200 || contentType != "audio/ogg" ||
        expected < 27 || expected > 2000000) {
      Serial.printf("Inbox audio: HTTP %d, type=%s, bytes=%d\n",
                    status, contentType.c_str(), expected);
      http.end(); return false;
    }
    File file = SD.open(compressed, FILE_WRITE);
    if (!file) { Serial.println("Inbox audio: cannot create SD file"); http.end(); return false; }
    // Known-length audio body: bounded, cancelable between chunks. The input
    // task keeps taps and blinking alive even during TLS/header waits.
    uint8_t buffer[1024];
    int received = 0;
    uint32_t progressAt = millis();
    const uint32_t started = millis();
    auto *stream = http.getStreamPtr();
    while (stream && received < expected && millis() - started < 30000) {
      if (inboundPreparationInterrupted()) break;
      const int available = stream->available();
      if (available > 0) {
        const size_t wanted = min(size_t(expected - received), min(sizeof(buffer), size_t(available)));
        const int count = stream->read(buffer, wanted);
        if (count <= 0 || file.write(buffer, count) != size_t(count)) break;
        received += count;
        progressAt = millis();
      } else {
        if (!stream->connected() || millis() - progressAt > 5000) break;
        delay(1);
      }
    }
    file.close(); http.end(); client.stop();
    downloaded = received == expected;
  } // Destroy TLS buffers before allocating the Opus decoder.
  if (!downloaded) { Serial.println("Inbox audio: incomplete SD download"); SD.remove(compressed); return false; }
  const bool decoded = convertAudio(compressed, temp, false, true, true);
  SD.remove(compressed);
  if (!decoded) { Serial.println("Inbox audio: decode failed or deferred; message remains queued"); return false; }
  if (!validAudioFile(temp)) { SD.remove(temp); return false; }
  if (!SD.rename(temp, target)) { Serial.println("Inbox audio: could not finalize SD file"); SD.remove(temp); return false; }
  Serial.println("New Telegram voice note ready");
  noteCloudActivity();
  updateIndicators(); return true;
}

bool pollInbox() {
  if (!cardReady) {
    Serial.println("Inbox poll skipped: SD=not-ready");
    return false;
  }
  if (WiFi.status() != WL_CONNECTED || !timeReady()) {
    Serial.printf("Inbox poll skipped: Wi-Fi status=%d, clock=%s\n",
                  int(WiFi.status()), timeReady() ? "ready" : "not-ready");
    return false;
  }
  String listing;
  {
  NetworkClientSecure client;
  HTTPClient http;
  if (!beginHttps(http, client, relayUrl + "/v1/inbox-lines")) {
    Serial.println("Inbox poll: HTTPS setup failed");
    serviceReady = false;
    return false;
  }
  const bool activePoll = pip::inActiveWindow(static_cast<uint32_t>(millis()),
                                               static_cast<uint32_t>(lastActivity));
  Serial.printf("Inbox poll: mode=%s interval=%us\n", activePoll ? "active" : "quiet",
                (activePoll ? pip::kActivePollMs : pip::kQuietPollMs) / 1000);
  const char *responseHeaders[] = {"Content-Length", "Transfer-Encoding", "X-Pipbox-Ready"};
  http.collectHeaders(responseHeaders, 3);
  const int status = http.GET();
  const int responseSize = http.getSize();
  const String readyHeader = http.header("X-Pipbox-Ready");
  Serial.printf("Inbox poll: HTTP %d, ready=%s, size %d, length=%s, transfer=%s, heap=%u/%u\n",
                status, readyHeader.c_str(), responseSize, http.header("Content-Length").c_str(),
                http.header("Transfer-Encoding").c_str(), ESP.getFreeHeap(),
                heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
  // 200 means the shared Worker accepted this box. X-Pipbox-Ready: false (or
  // HTTP 503 once that Worker is deployed) means Telegram is not paired.
  // A 200 without the header is the Worker build from before this fold-in.
  if (status != 200 || readyHeader.equalsIgnoreCase("false")) {
    serviceReady = false;
    http.end();
    return false;
  }
  serviceReady = true;
  char response[pip::INBOX_BODY_LIMIT + 1];
  size_t received = 0;
  InboxReader reader(client);
  const bool chunked = http.header("Transfer-Encoding").equalsIgnoreCase("chunked");
  if (!pip::inboxBody(reader, responseSize, chunked, response, received)) {
    Serial.println("Inbox poll: incomplete, oversized, or timed-out body; queue retained");
    http.end(); client.stop(); return false;
  }
  listing = String(response, received);
  if (listing.length() != received) {
    http.end(); client.stop(); return false;
  }
  http.end(); client.stop();
  }
  Serial.printf("Inbox poll: received %u bytes\n", unsigned(listing.length()));
  unsigned int unreadCount = 0;
  String unseen[30];
  String unseenPaths[30];
  size_t unseenCount = 0;
  String oldest;
  String downloadStamp;
  String downloadId;
  int start = 0;
  while (start < listing.length()) {
    int end = listing.indexOf('\n', start);
    if (end < 0) end = listing.length();
    String line = listing.substring(start, end);
    line.trim();
    if (!pip::inboxLine(line.c_str(), line.length())) {
      Serial.println("Inbox poll: malformed listing; previous queue retained");
      return false;
    }
    const String stamp = line.substring(0, 13);
    const String id = line.substring(14);
    if (!SD.exists(playedMarker(id))) {
      ++unreadCount;
      const String path = "/i_" + stamp + "_" + id + ".wav";
      if (unseenCount < 30 && !SD.exists("/n_" + id + ".seen")) {
        unseen[unseenCount] = id;
        unseenPaths[unseenCount++] = path;
      }
      if (oldest.isEmpty() || path < oldest) oldest = path;
      if ((!SD.exists(path) || !validAudioFile(path)) &&
          (downloadStamp.isEmpty() || stamp + id < downloadStamp + downloadId)) {
        downloadStamp = stamp;
        downloadId = id;
      }
    }
    start = end + 1;
  }
  for (size_t i = 0; i < 30; ++i) {
    arrivalIds[i] = i < unseenCount ? unseen[i] : String();
    arrivalPaths[i] = i < unseenCount ? unseenPaths[i] : String();
  }
  arrivalCount = unseenCount;
  serverUnreadCount = unreadCount;
  oldestServerPath = oldest;
  Serial.printf("Inbox poll: %u unread message(s) on relay\n", serverUnreadCount);
  updateIndicators();
  // Return before starting another TLS request: release this parser stack.
  // Boost once per missing note. Repeating the same id must not pin the box
  // at the 15-second poll (an unplayed or stuck file can fall back to 60s).
  if (!downloadId.isEmpty() && downloadId != lastBoostedDownloadId) {
    lastBoostedDownloadId = downloadId;
    noteCloudActivity();
  }
  pendingDownloadStamp = downloadStamp;
  pendingDownloadId = downloadId;
  return true;
}

bool markPlayed(const String &id) {
  if (!serviceReady) return false;
  NetworkClientSecure client;
  HTTPClient http;
  if (!beginHttps(http, client,
                  relayUrl + "/v1/messages/" + id + "/played")) return false;
  const int status = http.POST(static_cast<uint8_t *>(nullptr), 0);
  http.end();
  return status == 200;
}

bool removeLocalPlayedAudio(const String &id) {
  File root = SD.open("/");
  if (!root) return false;
  String path;
  File file = root.openNextFile();
  while (file) {
    const String name = baseName(String(file.name()));
    if (!file.isDirectory() && name.length() == 52 &&
        name.startsWith("i_") && name.substring(16, 48) == id &&
        name.endsWith(".wav")) {
      path = "/" + name;
      file.close();
      break;
    }
    file.close();
    file = root.openNextFile();
  }
  root.close();
  return path.isEmpty() || SD.remove(path);
}

void tryOnePlayedReceipt() {
  if (!serviceReady || !cardReady) return;
  File root = SD.open("/");
  if (!root) return;
  String id;
  File file = root.openNextFile();
  while (file) {
    const String name = baseName(String(file.name()));
    if (!file.isDirectory() && name.startsWith("p_") &&
        name.endsWith(".ack") && name.length() == 38 &&
        isHexId(name.substring(2, 34))) {
      id = name.substring(2, 34);
      file.close();
      break;
    }
    file.close();
    file = root.openNextFile();
  }
  root.close();
  if (!id.isEmpty() && removeLocalPlayedAudio(id) && markPlayed(id)) {
    SD.remove(playedMarker(id));
    SD.remove("/n_" + id + ".seen");
  }
}

bool drainSpeaker() {
  // Installed core queues 6 * 240 DMA frames; padding drains all real audio.
  memset(stereoFrames, 0, sizeof(stereoFrames));
  for (int i = 0; i < 8; ++i)
    if (speaker.write(reinterpret_cast<const uint8_t *>(stereoFrames),
                      sizeof(stereoFrames)) != sizeof(stereoFrames)) return false;
  return true;
}

bool writeChime(bool arrival) {
  const pip::Chime kind = arrival ? pip::Chime::Arrival : pip::Chime::Playback;
  for (uint32_t offset = 0; offset < pip::chimeSamples(kind); offset += 256) {
    if (inputHeld.load() || (arrival && interactionPending())) return false;
    const size_t frames = min(uint32_t(256), pip::chimeSamples(kind) - offset);
    for (size_t i = 0; i < frames; ++i) {
      const int16_t value = pip::chimeSample(kind, offset + i);
      stereoFrames[2*i] = stereoFrames[2*i+1] = value;
    }
    const size_t bytes = frames * 2 * sizeof(int16_t);
    if (speaker.write(reinterpret_cast<const uint8_t *>(stereoFrames), bytes) != bytes) return false;
  }
  return true;
}

void announceArrivals() {
  if (!arrivalCount || !unreadPending.load() || recording || interactionPending() ||
      (lastChimeAttempt && millis() - lastChimeAttempt < 5000)) return;
  bool needed = false;
  bool ready[30] = {};
  for (size_t i=0; i<arrivalCount; ++i) {
    ready[i] = !arrivalIds[i].isEmpty() &&
        !SD.exists(playedMarker(arrivalIds[i])) && validAudioFile(arrivalPaths[i]);
    needed = needed || ready[i];
  }
  if (!needed) return;
  lastChimeAttempt = millis();
  keepAmplifierSilent();
  speaker.setPins(I2S_BCLK_PIN, I2S_WS_PIN, AMP_DATA_PIN);
  if (!speaker.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT,
                     I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH)) {
    keepAmplifierSilent(); return;
  }
  // Start I2S clocks with silence before the first audible note.
  const bool complete = drainSpeaker() && drainSpeaker() && writeChime(true) && drainSpeaker();
  speaker.end();
  keepAmplifierSilent();
  if (!complete) return; // Defer during interaction; no message is consumed.
  for (size_t i=0; i<arrivalCount; ++i) {
    if (!ready[i]) continue;
    File marker = SD.open("/n_" + arrivalIds[i] + ".seen", FILE_WRITE);
    if (marker) marker.close();
    else Serial.println("Arrival receipt could not be saved; chime may repeat");
    arrivalIds[i] = "";
  }
  // Keep unprepared candidates for the next download/poll.
  Serial.println("Ready-message chime played");
}

bool playFile(const String &path) {
  File file = SD.open(path, FILE_READ);
  uint8_t header[44];
  if (!file || file.read(header, sizeof(header)) != sizeof(header) ||
      !pip::validWav(header, file.size())) {
    if (file) file.close();
    return false;
  }
  keepAmplifierSilent();
  speaker.setPins(I2S_BCLK_PIN, I2S_WS_PIN, AMP_DATA_PIN);
  if (!speaker.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT,
                     I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH)) {
    file.close();
    keepAmplifierSilent();
    return false;
  }
  playbackActive.store(true);
  bool complete = drainSpeaker() && drainSpeaker() && writeChime(false) &&
                  drainSpeaker() && drainSpeaker();
  if (complete) Serial.println("Playback chime complete; starting voice");
  while (complete && file.available()) {
    if (inputHeld.load()) {
      Serial.println("Playback paused for recording; message kept");
      complete = false;
      break;
    }
    const size_t bytes = file.read(reinterpret_cast<uint8_t *>(monoFrames),
                                   sizeof(monoFrames));
    const size_t count = bytes / sizeof(monoFrames[0]);
    if (count == 0) {
      complete = false;
      break;
    }
    for (size_t i = 0; i < count; ++i) {
      stereoFrames[2 * i] = monoFrames[i];
      stereoFrames[2 * i + 1] = monoFrames[i];
    }
    const size_t wanted = count * 2 * sizeof(stereoFrames[0]);
    if (speaker.write(reinterpret_cast<const uint8_t *>(stereoFrames),
                      wanted) != wanted) {
      complete = false;
      break;
    }
  }
  if (complete) complete = drainSpeaker();
  speaker.end();
  playbackActive.store(false);
  file.close();
  keepAmplifierSilent();
  return complete;
}

void playNextUnread() {
  String path = firstFileWithPrefix("i_");
  if (!oldestServerPath.isEmpty() &&
      (path.isEmpty() || oldestServerPath < path) && !SD.exists(oldestServerPath)) {
    pendingPlayback = true;
    Serial.println("Oldest message still downloading; playback requested");
    lastPoll = 0;
    return;
  }
  if (path.isEmpty()) {
    Serial.println("Button tap: refreshing inbox");
    pendingPlayback = true;
    lastPoll = 0;
    return;
  }
  const String name = baseName(path);
  if (name.length() != 52) { Serial.println("Invalid inbox filename"); return; }  // i_ + 13 digits + _ + 32 hex + .wav
  const String id = name.substring(16, 48);
  if (!isHexId(id)) return;
  Serial.println("Playing received message");
  if (!playFile(path)) {
    Serial.println("Playback failed; message kept for retry");
    return;
  }
  const String markerPath = playedMarker(id);
  File marker = SD.open(markerPath, FILE_WRITE);
  if (!marker) {
    Serial.println("Could not save played receipt; message kept");
    return;
  }
  marker.close();
  for (size_t i=0; i<arrivalCount; ++i)
    if (arrivalIds[i] == id) arrivalIds[i] = "";
  const bool removed = SD.remove(path);
  if (path == oldestServerPath) oldestServerPath = "";
  if (serverUnreadCount > 0) --serverUnreadCount;
  updateIndicators();
  // Persist the receipt before network work; a later task retries its POST.
  // This lets the next tap/hold be handled immediately, including offline.
  Serial.printf("Playback complete; receipt saved, local removed=%d\n", removed);
  lastOutbox = 0;
  lastPoll = 0;
}

bool startRecording() {
  if (!cardReady) return false;
  const String id = newMessageId();
  recordingPath = "/r_" + id + ".part";
  recordingFinalPath = "/o_" + id + ".wav";
  recordingFile = SD.open(recordingPath, FILE_WRITE);
  if (!recordingFile) return false;
  uint8_t header[44];
  wavHeader(header, 0);
  if (recordingFile.write(header, sizeof(header)) != sizeof(header)) {
    recordingFile.close();
    SD.remove(recordingPath);
    return false;
  }
  keepAmplifierSilent();
  microphone.setPins(I2S_BCLK_PIN, I2S_WS_PIN, -1, MIC_DATA_PIN);
  if (!microphone.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_32BIT,
                        I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT)) {
    recordingFile.close();
    SD.remove(recordingPath);
    return false;
  }
  recordedSamples = 0;
  recordingFailed = false;
  recordingFull = false;
  recording = true;
  digitalWrite(RECORDING_LED_PIN, HIGH);
  Serial.println("Recording message...");
  return true;
}

void recordChunk() {
  if (recordingFailed || recordingFull) {
    delay(5);
    return;
  }
  const size_t bytes = microphone.readBytes(
      reinterpret_cast<char *>(micFrames), sizeof(micFrames));
  const size_t count = min(bytes / sizeof(micFrames[0]),
                           MAX_SAMPLES - recordedSamples);
  for (size_t i = 0; i < count; ++i) monoFrames[i] = convertSample(micFrames[i]);
  const size_t wanted = count * sizeof(monoFrames[0]);
  if (count && recordingFile.write(reinterpret_cast<const uint8_t *>(monoFrames),
                                   wanted) != wanted) {
    recordingFailed = true;
    digitalWrite(RECORDING_LED_PIN, LOW);
    Serial.println("SD write failed");
    return;
  }
  recordedSamples += count;
  if (recordedSamples >= MAX_SAMPLES) {
    recordingFull = true;
    digitalWrite(RECORDING_LED_PIN, LOW);
    Serial.println("30-second limit reached; release button");
  }
}

void finishRecording() {
  microphone.end();
  recording = false;
  digitalWrite(RECORDING_LED_PIN, LOW);
  keepAmplifierSilent();
  const uint32_t dataBytes = recordedSamples * sizeof(int16_t);
  bool saved = !recordingFailed && recordedSamples >= SAMPLE_RATE / 10 &&
               recordingFile.seek(0);
  uint8_t header[44];
  wavHeader(header, dataBytes);
  if (saved) saved = recordingFile.write(header, sizeof(header)) == sizeof(header);
  recordingFile.close();
  if (!saved) {
    if (!recordingFailed && recordedSamples < SAMPLE_RATE / 10) {
      SD.remove(recordingPath); // Intentional sub-100 ms accidental press.
      Serial.println("Recording too short; discarded");
    } else {
      pipoutbox::quarantine(recordingPath);
      Serial.println("Recording could not be finalized; retained for recovery");
    }
    return;
  }
  if (!pipoutbox::validFile(recordingPath)) {
    pipoutbox::quarantine(recordingPath);
    Serial.println("Recording validation failed; message not sent");
    return;
  }
  if (SD.exists(recordingFinalPath) || !SD.rename(recordingPath, recordingFinalPath)) {
    Serial.println("OUTBOX_COMMIT_FAILED: temporary recording retained for boot recovery");
    return;
  }
  recordingPath = recordingFinalPath;
  Serial.println("Message saved to SD outbox");
  lastOutbox = 0;  // Upload from idle loop, never inside the release handler.
  noteCloudActivity();
}

void handleButton() {
  if (!controlsReady) return;
  if (inputOverflow.exchange(false)) Serial.println("INPUT_QUEUE_FULL: some presses were lost");
  pip::ButtonEvent event;
  while (xQueueReceive(buttonEvents, &event, 0) == pdTRUE) {
    switch (event.action) {
      case pip::ButtonAction::Tap:
        if (!recording) {
          pendingPlayback = false;
          Serial.println("Button short tap detected");
          playNextUnread();
        }
        break;
      case pip::ButtonAction::Hold:
        if (inputDown.load() && inputPressId.load() == event.pressId && !recording) {
          recordingPressId = event.pressId;
          if (!startRecording()) Serial.println("Cannot start recording: check SD and I2S");
        } else {
          Serial.println("Hold ended while busy; hold again until red LED lights");
        }
        break;
      case pip::ButtonAction::Release:
        if (recording && recordingPressId == event.pressId) finishRecording();
        break;
      default: break;
    }
  }
  // A full event queue must never leave a recording running after release.
  if (recording && !inputDown.load()) finishRecording();
}

void serviceNetwork() {
  if (interactionPending() || recording) return;
  if (boxRole.isEmpty() || wifiSsid.isEmpty() || relayUrl.isEmpty() ||
      boxToken.isEmpty()) return;
  if (WiFi.status() != WL_CONNECTED) {
    serviceReady = false;
    if (millis() - lastWifiAttempt >= WIFI_RETRY_MS) {
      lastWifiAttempt = millis();
      Serial.printf("Wi-Fi not connected (status %d); retrying\n", int(WiFi.status()));
      WiFi.reconnect();
    }
    return;
  }
  if (!timeReady()) {
    if (millis() - lastNetworkDiagnostic >= WIFI_RETRY_MS) {
      lastNetworkDiagnostic = millis();
      Serial.println("Waiting for network clock before HTTPS");
    }
    return;
  }
  // One request: inbox listing plus readiness. No separate /v1/health timer.
  const uint32_t nowMs = static_cast<uint32_t>(millis());
  if (pip::pollDue(nowMs, static_cast<uint32_t>(lastPoll), static_cast<uint32_t>(lastActivity))) {
    const bool fresh = pollInbox();
    lastPoll = millis();
    if (lastPoll == 0) lastPoll = 1;
    if (fresh && pendingPlayback && serverUnreadCount == 0 && firstFileWithPrefix("i_").isEmpty()) {
      pendingPlayback = false;
      Serial.println("No messages waiting");
    }
    return;
  }
  if (!serviceReady) return;
  if (!pendingDownloadId.isEmpty()) {
    const String stamp = pendingDownloadStamp;
    const String id = pendingDownloadId;
    pendingDownloadStamp = "";
    pendingDownloadId = "";
    downloadMessage(stamp, id);
    Serial.printf("Preparation returned: minimum loop stack remaining=%u bytes\n",
                  unsigned(uxTaskGetStackHighWaterMark(nullptr)));
    return;
  }
  if (lastOutbox == 0 || millis() - lastOutbox >= OUTBOX_MS) {
    tryOnePlayedReceipt();
    if (!interactionPending()) tryOneOutbox();
    lastOutbox = millis();
    updateIndicators();
  }
}

void setup() {
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  pinMode(SERVICE_LED_PIN, OUTPUT);
  pinMode(UNREAD_LED_PIN, OUTPUT);
  pinMode(RECORDING_LED_PIN, OUTPUT);
  digitalWrite(SERVICE_LED_PIN, LOW);
  digitalWrite(UNREAD_LED_PIN, LOW);
  digitalWrite(RECORDING_LED_PIN, LOW);
  keepAmplifierSilent();
  Serial.begin(115200);
  Serial.setTimeout(50);
  Serial.printf("Pipbox %s\n", FIRMWARE_VERSION);
  Serial.println("Quiet inbox poll is 60s; readiness is part of that request");
  SPI.begin(SD_SCK_PIN, SD_MISO_PIN, SD_MOSI_PIN, SD_CS_PIN);
  cardReady = SD.begin(SD_CS_PIN, SPI, 1000000) && SD.cardType() != CARD_NONE;
  Serial.println(cardReady ? "SD ready" : "SD unavailable");
  if (cardReady) pipoutbox::recoverInterruptedRecordings();
  loadSettings();
  int hostStart = relayUrl.indexOf("://");
  hostStart = hostStart >= 0 ? hostStart + 3 : 0;
  int hostEnd = relayUrl.indexOf('/', hostStart);
  if (hostEnd < 0) hostEnd = relayUrl.length();
  const String relayHost = relayUrl.substring(hostStart, hostEnd);
  Serial.printf("Box role=%s, relay host=%s\n", boxRole.c_str(), relayHost.c_str());
  buttonEvents = xQueueCreate(16, sizeof(pip::ButtonEvent));
  controlsReady = buttonEvents && xTaskCreate(inputTask, "pipbox-input", 3072,
                                             nullptr, 2, nullptr) == pdPASS;
  if (!controlsReady) Serial.println("ERROR: input task unavailable; restart required");
  beginWifi();
  updateIndicators();
  Serial.println("Tap to play; hold to record and send");
}

void loop() {
  handleSerialConfiguration();
  handleButton();
  if (recording) {
    recordChunk();
    return;
  }
  if (pendingPlayback && !interactionPending()) {
    const String first = firstFileWithPrefix("i_");
    if (!first.isEmpty() && (oldestServerPath.isEmpty() || first <= oldestServerPath)) {
      pendingPlayback = false;
      playNextUnread();
      return;
    }
  }
  announceArrivals();
  serviceNetwork();
  delay(5);
}
