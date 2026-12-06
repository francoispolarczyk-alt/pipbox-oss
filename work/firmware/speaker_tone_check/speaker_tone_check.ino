#include <Arduino.h>
#include <ESP_I2S.h>
#include <math.h>

// First-box speaker check. The microphone and amplifier share BCLK and WS.
constexpr int AMP_BCLK_PIN = 26;
constexpr int AMP_WS_PIN = 25;
constexpr int AMP_DIN_PIN = 32;
constexpr int SAMPLE_RATE = 16000;
constexpr int TONE_FREQUENCY = 440;
constexpr int TONE_AMPLITUDE = 1000;  // Quiet first test on a 16-bit scale.
constexpr int BURST_MS = 250;
constexpr int CYCLE_MS = 2000;

I2SClass speaker;
int16_t frames[256 * 2];  // Interleaved left and right samples.
uint32_t frameNumber = 0;

void setup() {
  // Keep the data line low until I2S takes control of it.
  pinMode(AMP_DIN_PIN, OUTPUT);
  digitalWrite(AMP_DIN_PIN, LOW);

  Serial.begin(115200);
  delay(300);
  Serial.println("Speaker tone check starting");

  speaker.setPins(AMP_BCLK_PIN, AMP_WS_PIN, AMP_DIN_PIN);
  if (!speaker.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT,
                     I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH)) {
    Serial.println("ERROR: I2S speaker output did not start");
    while (true) delay(1000);
  }
  Serial.println("Speaker output started: short quiet tone every 2 seconds");
}

void loop() {
  for (size_t i = 0; i < 256; ++i, ++frameNumber) {
    const uint32_t msInCycle =
        (frameNumber * 1000ULL / SAMPLE_RATE) % CYCLE_MS;
    int16_t sample = 0;
    if (msInCycle < BURST_MS) {
      const float phase =
          2.0f * PI * TONE_FREQUENCY * (frameNumber % SAMPLE_RATE) / SAMPLE_RATE;
      sample = static_cast<int16_t>(TONE_AMPLITUDE * sinf(phase));
    }
    frames[2 * i] = sample;
    frames[2 * i + 1] = sample;
  }
  speaker.write(reinterpret_cast<uint8_t *>(frames), sizeof(frames));
}
