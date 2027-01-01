// =====================================================================
//  Selbstheilung: Watchdog, WLAN-Ueberwachung, Speicherwaechter,
//  taeglicher Neustart. Die Bruecke soll sich nach einem Haenger oder
//  WLAN-Ausfall ohne Druck auf den Reset-Knopf selbst wieder fangen.
// =====================================================================
#pragma once
#include <esp_task_wdt.h>
#include <esp_system.h>

static const uint32_t WDT_TIMEOUT_S = 120;    // loop() haengt laenger -> Neustart

uint32_t wifiLostAt = 0;          // millis, seit wann das WLAN weg ist (0 = verbunden)
uint32_t wifiReconnects = 0;
uint32_t lastWifiCheck = 0;
uint32_t lastProbe = 0;
uint8_t probeFails = 0;
uint32_t lowHeapSince = 0;
int lastDailyRestartDay = -1;
String bootCause;                 // warum zuletzt neu gestartet wurde

const char *resetReasonText(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return "Einschalten";
    case ESP_RST_SW: return "Neustart durch Software";
    case ESP_RST_PANIC: return "Absturz";
    case ESP_RST_INT_WDT: return "Watchdog (Interrupt)";
    case ESP_RST_TASK_WDT: return "Watchdog (Haenger)";
    case ESP_RST_WDT: return "Watchdog";
    case ESP_RST_BROWNOUT: return "Unterspannung";
    case ESP_RST_DEEPSLEEP: return "Tiefschlaf";
    case ESP_RST_EXT: return "Reset-Knopf";
    default: return "unbekannt";
  }
}

// geplanter Neustart mit Grund, der nach dem Start angezeigt wird
void healthRestart(const char *why) {
  prefs.putString("rc", why);
  prefs.putULong("runtime", runtimeSec);
  klimaBeforeRestart();
  delay(200);
  ESP.restart();
}

void healthSetup() {
  esp_reset_reason_t r = esp_reset_reason();
  bootCause = resetReasonText(r);
  if (r == ESP_RST_SW) {
    String why = prefs.getString("rc", "");
    if (why.length()) bootCause = why;
  }
  prefs.remove("rc");
  esp_task_wdt_init(WDT_TIMEOUT_S, true);
  esp_task_wdt_add(NULL);   // loop-Task ueberwachen
}

// Router erreichbar? (DNS-Port, sonst Web-Port) - erkennt "verbunden, aber tot"
bool gatewayReachable() {
  IPAddress gw = WiFi.gatewayIP();
  if (gw == IPAddress(0, 0, 0, 0)) return false;
  WiFiClient c;
  if (c.connect(gw, 53, 1500)) { c.stop(); return true; }
  if (c.connect(gw, 80, 1500)) { c.stop(); return true; }
  return false;
}

void healthLoop() {
  esp_task_wdt_reset();
  uint32_t now = millis();

  // ---------------- WLAN-Ueberwachung (nicht im Einrichtungsmodus)
  if (!apMode && now - lastWifiCheck >= 5000) {
    lastWifiCheck = now;
    if (WiFi.status() == WL_CONNECTED) {
      wifiLostAt = 0;
    } else {
      if (!wifiLostAt) wifiLostAt = now;
      uint32_t lost = now - wifiLostAt;
      if (lost > 300000UL) {
        healthRestart("WLAN 5 min weg");
      } else if (lost > 30000UL && (lost / 5000) % 12 == 6) {   // alle 60 s neu anmelden
        wifiReconnects++;
        WiFi.disconnect();
        WiFi.begin(cfg.ssid.c_str(), cfg.pass.c_str());
      }
    }
  }

  // ---------------- "Zombie-WLAN": verbunden, aber Router nicht erreichbar
  if (!apMode && WiFi.status() == WL_CONNECTED && now - lastProbe >= 300000UL) {
    lastProbe = now;
    if (gatewayReachable()) {
      probeFails = 0;
    } else if (++probeFails == 2) {
      wifiReconnects++;
      WiFi.disconnect();
      WiFi.begin(cfg.ssid.c_str(), cfg.pass.c_str());
    } else if (probeFails >= 4) {
      healthRestart("Router nicht erreichbar");
    }
  }

  // ---------------- Speicherwaechter: groesster freier Block zu klein -> Neustart
  if (ESP.getMaxAllocHeap() < 24000) {
    if (!lowHeapSince) lowHeapSince = now;
    else if (now - lowHeapSince > 600000UL) healthRestart("Speicher knapp");
  } else {
    lowHeapSince = 0;
  }

  // ---------------- taeglicher Neustart um 04:00 (vorsorglich, Einstellungen bleiben)
  if (cfg.dailyRestart && timeValid() && now > 3600000UL) {
    time_t t = time(nullptr);
    struct tm tmv;
    localtime_r(&t, &tmv);
    if (tmv.tm_hour == 4 && tmv.tm_min == 0 && lastDailyRestartDay != tmv.tm_yday && !boost.active) {
      lastDailyRestartDay = tmv.tm_yday;
      healthRestart("Taeglicher Neustart 04:00");
    }
  }
}

void healthToJson(JsonObject o) {
  o["bootCause"] = bootCause;
  o["uptimeS"] = millis() / 1000;
  o["freeHeap"] = ESP.getFreeHeap();
  o["minFreeHeap"] = ESP.getMinFreeHeap();
  o["maxAlloc"] = ESP.getMaxAllocHeap();
  o["wifiReconnects"] = wifiReconnects;
  o["dailyRestart"] = cfg.dailyRestart;
}
