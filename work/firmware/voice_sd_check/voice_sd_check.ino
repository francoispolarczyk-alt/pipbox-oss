#include <Arduino.h>
#include <ESP_I2S.h>
#include <SPI.h>
#include <SD.h>

// One-box bench test: hold the small button to record up to two seconds;
// release it to hear the recording through the speaker.
constexpr int BUTTON_PIN = 27;
constexpr int LED_PIN = 13;
constexpr int MESSAGE_LED_PIN = 14;
constexpr int RECORDING_LED_PIN = 16;  // RX2 on this ESP32 adapter
constexpr int SD_CS_PIN = 17;          // TX2 on this ESP32 adapter
constexpr int SD_SCK_PIN = 18;
constexpr int SD_MISO_PIN = 19;
constexpr int SD_MOSI_PIN = 23;
constexpr int BCLK_PIN = 26;
constexpr int WS_PIN = 25;
constexpr int MIC_SD_PIN = 33;
constexpr int AMP_DIN_PIN = 32;
constexpr int SAMPLE_RATE = 16000;
constexpr size_t MAX_SAMPLES = SAMPLE_RATE * 2;

I2SClass microphone;
I2SClass speaker;
int16_t recording[MAX_SAMPLES];
int32_t inputFrames[256];
int16_t outputFrames[256 * 2];
size_t recordedSamples = 0;
bool isRecording = false;
bool lastPressed = false;
unsigned long lastButtonChange = 0;
bool sdCheckPassed = false;

void checkSdCard() {
  SPI.begin(SD_SCK_PIN, SD_MISO_PIN, SD_MOSI_PIN, SD_CS_PIN);
  if (!SD.begin(SD_CS_PIN, SPI, 1000000)) {
    Serial.println("SD CHECK: FAIL (reader did not start)");
    return;
  }
  if (SD.cardType() == CARD_NONE) {
    Serial.println("SD CHECK: FAIL (no card detected)");
    return;
  }

  const char *path = "/voicebox-check.txt";
  SD.remove(path);
  File output = SD.open(path, FILE_WRITE);
  if (!output) {
    Serial.println("SD CHECK: FAIL (cannot create file)");
    return;
  }
  output.println("VOICEBOX_SD_OK");
  output.close();

  File input = SD.open(path, FILE_READ);
  if (!input) {
    Serial.println("SD CHECK: FAIL (cannot reopen file)");
    return;
  }
  String content = input.readStringUntil('\n');
  input.close();
  content.trim();
  sdCheckPassed = content == "VOICEBOX_SD_OK";
  Serial.println(sdCheckPassed ? "SD CHECK: PASS (write and read)"
                               : "SD CHECK: FAIL (file content mismatch)");
}

void keepAmplifierSilent() {
  pinMode(AMP_DIN_PIN, OUTPUT);
  digitalWrite(AMP_DIN_PIN, LOW);
}

int16_t convertSample(int32_t raw) {
  // INMP441 data is a signed 24-bit sample in a 32-bit I2S slot.
  // Start at a modest playback level and clip safely to 16 bits.
  const int32_t scaled = raw >> 14;
  if (scaled > INT16_MAX) return INT16_MAX;
  if (scaled < INT16_MIN) return INT16_MIN;
  return static_cast<int16_t>(scaled);
}

bool startRecording() {
  keepAmplifierSilent();
  recordedSamples = 0;
  microphone.setPins(BCLK_PIN, WS_PIN, -1, MIC_SD_PIN);
  if (!microphone.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_32BIT,
                        I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT)) {
    Serial.println("ERROR: microphone did not start");
    return false;
  }
  digitalWrite(LED_PIN, HIGH);
  digitalWrite(RECORDING_LED_PIN, HIGH);
  isRecording = true;
  Serial.println("Recording...");
  return true;
}

void recordChunk() {
  if (recordedSamples >= MAX_SAMPLES) {
    delay(10);
    return;
  }
  const size_t bytes = microphone.readBytes(
      reinterpret_cast<char *>(inputFrames), sizeof(inputFrames));
  const size_t count = min(bytes / sizeof(inputFrames[0]),
                           MAX_SAMPLES - recordedSamples);
  for (size_t i = 0; i < count; ++i) {
    recording[recordedSamples++] = convertSample(inputFrames[i]);
  }
}

void playRecording() {
  microphone.end();
  isRecording = false;
  digitalWrite(LED_PIN, LOW);
  digitalWrite(RECORDING_LED_PIN, LOW);
  keepAmplifierSilent();

  Serial.print("Recorded samples: ");
  Serial.println(recordedSamples);
  if (recordedSamples < SAMPLE_RATE / 10) return;

  speaker.setPins(BCLK_PIN, WS_PIN, AMP_DIN_PIN);
  if (!speaker.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT,
                     I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH)) {
    Serial.println("ERROR: speaker did not start");
    keepAmplifierSilent();
    return;
  }

  Serial.println("Playing...");
  for (size_t offset = 0; offset < recordedSamples; offset += 256) {
    const size_t count = min(static_cast<size_t>(256),
                             recordedSamples - offset);
    for (size_t i = 0; i < count; ++i) {
      const int16_t sample = recording[offset + i];
      outputFrames[2 * i] = sample;
      outputFrames[2 * i + 1] = sample;
    }
    speaker.write(reinterpret_cast<const uint8_t *>(outputFrames),
                  count * 2 * sizeof(int16_t));
  }
  speaker.end();
  keepAmplifierSilent();
  Serial.println("Ready for another message");
}

void setup() {
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);
  pinMode(MESSAGE_LED_PIN, OUTPUT);
  pinMode(RECORDING_LED_PIN, OUTPUT);
  digitalWrite(MESSAGE_LED_PIN, LOW);
  digitalWrite(RECORDING_LED_PIN, LOW);
  keepAmplifierSilent();
  Serial.begin(115200);
  // Briefly light each newly wired LED so both circuits can be checked.
  digitalWrite(MESSAGE_LED_PIN, HIGH);
  delay(800);
  digitalWrite(MESSAGE_LED_PIN, LOW);
  delay(300);
  digitalWrite(RECORDING_LED_PIN, HIGH);
  delay(800);
  digitalWrite(RECORDING_LED_PIN, LOW);
  checkSdCard();
  Serial.println("Voice echo check ready: hold button, speak, release");
}

void loop() {
  const bool pressed = digitalRead(BUTTON_PIN) == LOW;
  if (pressed != lastPressed && millis() - lastButtonChange >= 30) {
    lastButtonChange = millis();
    lastPressed = pressed;
    if (pressed) {
      startRecording();
    } else if (isRecording) {
      playRecording();
    }
  }
  if (isRecording && lastPressed) recordChunk();
  else delay(5);
}
