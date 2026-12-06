#include <Arduino.h>
#include <ESP_I2S.h>

// Pins already connected on the first box.
constexpr int LED_PIN = 13;
constexpr int BUTTON_PIN = 27;
constexpr int MIC_SCK_PIN = 26;
constexpr int MIC_WS_PIN = 25;
constexpr int MIC_SD_PIN = 33;

I2SClass microphone;
int32_t samples[128];
int32_t windowMin = INT32_MAX;
int32_t windowMax = INT32_MIN;
unsigned long lastReport = 0;

void setup() {
  pinMode(LED_PIN, OUTPUT);
  pinMode(BUTTON_PIN, INPUT_PULLUP);

  Serial.begin(115200);
  delay(1000);
  Serial.println("Starting microphone level check...");

  // L/R is wired to GND, so the INMP441 transmits in the left I2S slot.
  microphone.setPins(MIC_SCK_PIN, MIC_WS_PIN, -1, MIC_SD_PIN);
  if (!microphone.begin(I2S_MODE_STD, 16000, I2S_DATA_BIT_WIDTH_32BIT,
                        I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT)) {
    Serial.println("ERROR: Could not start I2S microphone.");
    while (true) {
      delay(1000);
    }
  }

  Serial.println("Microphone started. Speak or clap near it; watch for the level to rise.");
}

void loop() {
  digitalWrite(LED_PIN, digitalRead(BUTTON_PIN) == LOW ? HIGH : LOW);

  const size_t bytesRead = microphone.readBytes(
      reinterpret_cast<char *>(samples), sizeof(samples));

  for (size_t i = 0; i < bytesRead / sizeof(samples[0]); ++i) {
    // The INMP441's 24-bit signed audio is carried in a 32-bit I2S slot.
    const int32_t sample = samples[i] >> 8;
    if (sample < windowMin) windowMin = sample;
    if (sample > windowMax) windowMax = sample;
  }

  if (millis() - lastReport >= 500) {
    if (windowMin <= windowMax) {
      Serial.print("Mic level: ");
      Serial.println(windowMax - windowMin);
    } else {
      Serial.println("No microphone samples received.");
    }
    windowMin = INT32_MAX;
    windowMax = INT32_MIN;
    lastReport = millis();
  }
}
