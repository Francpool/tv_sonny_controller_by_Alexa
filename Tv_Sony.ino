
#include <Arduino.h>
#define ENABLE_DEBUG
#ifdef ESP32
  #include <WiFi.h>
#else
  #include <ESP8266WiFi.h>
#endif

#include "PinDefinitionsAndMore.h"
#include <IRremote.hpp>
#include "SinricPro.h"
#include "SinricProTV.h"

// -------------------------------------------------------------------------
// CREDENCIALES
// -------------------------------------------------------------------------
#define WIFI_SSID     "VELSI"
#define WIFI_PASS     "Melchor*19-57"
#define APP_KEY       "dbbd1d7d-57dd-419a-93f2-4cf9898f93b9" // Copiar del portal SinricPro (Credenciales)
#define APP_SECRET    "ddf6b1eb-fdb0-4326-94fe-223f3f18aaa6-29a5ce3e-2412-43b7-a1d7-28c9376e8a09" // Copiar del portal SinricPro (Credenciales)
#define TV_ID         "6b09a215814fdde8897aae28" // ID del dispositivo TV en 

#define SERIAL_BAUDRATE 115200

// Códigos IR Sony SIRC (12 bits)
#define SONY_POWER    0xA90
#define SONY_VOL_UP   0x490
#define SONY_VOL_DOWN 0xC90
#define SONY_CH_UP    0x090
#define SONY_CH_DOWN  0x890
#define SONY_MUTE     0x290

const uint16_t SONY_DIGITS[10] = {
  0x910, 0x010, 0x810, 0x410, 0xC10,
  0x210, 0xA10, 0x610, 0xE10, 0x110
};

int currentVolume = 20;
unsigned long lastHeartbeat = 0;
unsigned long sinricConnectedAt = 0;

volatile uint16_t pendingCmd = 0;
volatile uint8_t pendingRepeats = 0;
volatile int pendingChannel = -1;

void sendSony(uint16_t command, uint8_t repeats = 3) {
  for (uint8_t i = 0; i < repeats; i++) {
    IrSender.sendSony(command, 12);
    delay(45);
    yield();
  }
  digitalWrite(IR_SEND_PIN, LOW);
}

// -------------------------------------------------------------------------
// CALLBACKS DE SINRIC PRO TV
// -------------------------------------------------------------------------

bool onPowerState(const String &deviceId, bool &state) {
  if (millis() - sinricConnectedAt < 15000) {
    Serial.println("[TV] Power ignorado (ventana de seguridad post-conexion)");
    return true;
  }

  Serial.printf("[TV] Power: %s\n", state ? "ON" : "OFF");
  pendingCmd = SONY_POWER;
  pendingRepeats = 3;
  return true;
}

bool onAdjustVolume(const String &deviceId, int &volumeDelta, bool volumeDefault) {
  Serial.printf("[TV] Adjust volume by: %d\n", volumeDelta);
  int steps = volumeDefault ? 4 : abs(volumeDelta);
  if (steps > 15) steps = 15;

  pendingCmd = (volumeDelta > 0) ? SONY_VOL_UP : SONY_VOL_DOWN;
  pendingRepeats = steps;

  currentVolume = constrain(currentVolume + volumeDelta, 0, 100);
  volumeDelta = currentVolume;
  return true;
}

bool onSetVolume(const String &deviceId, int &volume) {
  Serial.printf("[TV] Set volume to: %d\n", volume);
  int diff = volume - currentVolume;
  int steps = abs(diff);
  if (steps > 15) steps = 15;

  if (diff != 0) {
    pendingCmd = (diff > 0) ? SONY_VOL_UP : SONY_VOL_DOWN;
    pendingRepeats = steps;
  }
  currentVolume = volume;
  return true;
}

bool onMute(const String &deviceId, bool &mute) {
  Serial.printf("[TV] Mute: %s\n", mute ? "ON" : "OFF");
  pendingCmd = SONY_MUTE;
  pendingRepeats = 3;
  return true;
}

bool onSkipChannels(const String &deviceId, const int channelCount, String &channelName) {
  Serial.printf("[TV] Skip channels: %d\n", channelCount);
  pendingCmd = (channelCount > 0) ? SONY_CH_UP : SONY_CH_DOWN;
  pendingRepeats = constrain(abs(channelCount), 1, 5);
  return true;
}

bool onChangeChannel(const String &deviceId, String &channel) {
  Serial.printf("[TV] Change to channel (string): %s\n", channel.c_str());
  int num = channel.toInt();
  if (num > 0 || channel == "0") {
    pendingChannel = num;
  }
  return true;
}

bool onChangeChannelNumber(const String &deviceId, int channelNumber, String &channelName) {
  Serial.printf("[TV] Change to channel number: %d\n", channelNumber);
  pendingChannel = channelNumber;
  return true;
}

// -------------------------------------------------------------------------
// SETUP Y LOOP
// -------------------------------------------------------------------------

void setupWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.hostname("SONY-TV");
  WiFi.setOutputPower(20.5);
  WiFi.setAutoReconnect(true);
  #ifndef ESP32
    WiFi.setSleepMode(WIFI_NONE_SLEEP);
  #endif

  Serial.printf("[WIFI] Connecting to %s", WIFI_SSID);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  while (WiFi.status() != WL_CONNECTED) {
    Serial.print(".");
    delay(250);
    yield();
  }
  Serial.printf("\n[WIFI] Connected - IP: %s\n", WiFi.localIP().toString().c_str());
  delay(1000);
}

void setupSinricPro() {
  SinricProTV &myTV = SinricPro[TV_ID];

  myTV.onPowerState(onPowerState);
  myTV.onAdjustVolume(onAdjustVolume);
  myTV.onSetVolume(onSetVolume);
  myTV.onMute(onMute);
  myTV.onSkipChannels(onSkipChannels);
  myTV.onChangeChannel(onChangeChannel);
  myTV.onChangeChannelNumber(onChangeChannelNumber);

  SinricPro.restoreDeviceStates(false);

  SinricPro.onConnected([]() {
    sinricConnectedAt = millis();
    Serial.println("[SinricPro] Connected");
  });
  SinricPro.onDisconnected([]() {
    Serial.println("[SinricPro] Disconnected");
  });

  SinricPro.begin(APP_KEY, APP_SECRET);
}

void setup() {
  pinMode(IR_SEND_PIN, OUTPUT);
  digitalWrite(IR_SEND_PIN, LOW);

  Serial.begin(SERIAL_BAUDRATE);
  delay(500);

  IrSender.begin(IR_SEND_PIN);
  digitalWrite(IR_SEND_PIN, LOW);

  setupWiFi();
  setupSinricPro();
}

void loop() {
  SinricPro.handle();

  if (millis() - lastHeartbeat > 5000) {
    lastHeartbeat = millis();
    Serial.printf("[SYS] Vivo | WiFi: %d | Sinric: %d | RSSI: %d dBm\n",
                  WiFi.status(), SinricPro.isConnected(), WiFi.RSSI());
  }

  if (pendingCmd != 0) {
    uint16_t cmd = pendingCmd;
    uint8_t reps = pendingRepeats;
    pendingCmd = 0;

    delay(50);
    if (cmd == SONY_CH_UP || cmd == SONY_CH_DOWN) {
      for (uint8_t step = 0; step < reps; step++) {
        sendSony(cmd, 3);
        delay(200);
        yield();
      }
    } else {
      sendSony(cmd, reps);
    }
  }

  if (pendingChannel >= 0) {
    int ch = pendingChannel;
    pendingChannel = -1;

    delay(50);
    String numStr = String(ch);
    for (unsigned int i = 0; i < numStr.length(); i++) {
      char c = numStr.charAt(i);
      if (c >= '0' && c <= '9') {
        sendSony(SONY_DIGITS[c - '0'], 3);
        delay(400);
        yield();
      }
    }
  }
}