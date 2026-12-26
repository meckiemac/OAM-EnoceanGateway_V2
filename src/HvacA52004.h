#pragma once
// A5-20-04 Heizkörper-Stellantrieb (z.B. HORA SmartDrive MX): Dekodieren, Kodieren und Zeitplan der Antwort.
// Bewusst ohne Arduino- und KNX-Abhängigkeiten, damit alles auf dem PC testbar ist (test/host/run.sh).
// Datenbytes immer in der Reihenfolge des Funktelegramms: db[0] = DB3 ... db[3] = DB0.
#include <stdint.h>
#include <string.h>

namespace a52004 {

// DB0 Antrieb -> Gateway
constexpr uint8_t RX_MST = 0x80; // Messung: 0 = aktiv, 1 = aus (in Lerntelegrammen: LRN-Typ, 1 = mit EEP)
constexpr uint8_t RX_LRN = 0x08; // 0 = Lerntelegramm, 1 = Datentelegramm
constexpr uint8_t RX_TS = 0x02;  // DB2: 0 = Vorlauftemperatur, 1 = am Gerät eingestellte Solltemperatur
constexpr uint8_t RX_FL = 0x01;  // DB1: 0 = Raumtemperatur, 1 = Fehlercode

// Gateway -> Antrieb
constexpr uint8_t TX_DB1_MC = 0x40;  // Messung: 0 = ein, 1 = aus
constexpr uint8_t TX_DB1_WUC = 0x3F; // Aufwachzyklus
constexpr uint8_t TX_DB0_LRN = 0x08;
constexpr uint8_t TX_DB0_BLC = 0x04; // Tasten am Gerät sperren
constexpr uint8_t TX_DB0_SER = 0x03; // Service-Befehl

enum class Telegram : uint8_t {
  Data,
  TeachIn,      // Lerntelegramm mit EEP, erwartet eine Antwort
  TeachInNoEep, // Lerntelegramm ohne EEP, keine Antwort möglich
};

// Inhalt eines Telegramms vom Antrieb. Temperaturen nur verwenden, wenn das zugehörige has... gesetzt ist.
struct Status {
  Telegram type = Telegram::Data;
  uint8_t position = 0; // 0..100 %
  bool hasFeed = false;
  float feed = 0; // Vorlauf 20..80 °C
  bool hasRoom = false;
  float room = 0; // Raum 10..30 °C
  bool hasLocalSetpoint = false;
  float localSetpoint = 0;  // am Gerät eingestellt 10..30 °C
  uint8_t failureCode = 0; // 0 = kein Fehler
};

inline Status decode(const uint8_t db[4]) {
  Status s;
  if (!(db[3] & RX_LRN)) {
    s.type = (db[3] & RX_MST) ? Telegram::TeachIn : Telegram::TeachInNoEep;
    return s;
  }

  const bool measuring = !(db[3] & RX_MST);
  s.position = db[0] > 100 ? 100 : db[0];

  if (db[3] & RX_TS) { // Einstellung des Nutzers, kein Messwert: gilt auch bei ausgeschalteter Messung
    s.hasLocalSetpoint = true;
    s.localSetpoint = 10.0f + db[1] * 20.0f / 255.0f;
  } else if (measuring) {
    s.hasFeed = true;
    s.feed = 20.0f + db[1] * 60.0f / 255.0f;
  }

  if (db[3] & RX_FL) {
    s.failureCode = db[2];
  } else if (measuring) {
    s.hasRoom = true;
    s.room = 10.0f + db[2] * 20.0f / 255.0f;
  }
  return s;
}

// Solltemperatur 10..30 °C -> 0..255, Werte ausserhalb werden begrenzt.
inline uint8_t setpointToRaw(float celsius) {
  if (!(celsius > 10.0f)) // fängt auch NaN ab
    return 0;
  if (celsius >= 30.0f)
    return 255;
  return (uint8_t)((celsius - 10.0f) * 255.0f / 20.0f + 0.5f);
}

// Werte für die Antwort auf ein Datentelegramm.
struct Reply {
  bool hasValve = false;    // Stellgrösse von KNX vorhanden?
  uint8_t valve = 0;        // Stellgrösse 0..100 %
  uint8_t actualPosition = 0; // zuletzt gemeldete Ventilstellung, Ersatz solange keine Stellgrösse da ist
  uint8_t setpointRaw = 128;  // Solltemperatur für das Display, siehe setpointToRaw()
  bool measurementOff = false;
  uint8_t wakeUpCycle = 0;        // 0..63
  uint8_t displayOrientation = 0; // 0..3 = 0/90/180/270 Grad
  bool buttonLock = false;
  uint8_t service = 0; // 0..3
};

inline void encode(const Reply &r, uint8_t db[4]) {
  const uint8_t valve = r.hasValve ? r.valve : r.actualPosition;
  db[0] = valve > 100 ? 100 : valve;
  db[1] = r.setpointRaw;
  db[2] = (r.wakeUpCycle & TX_DB1_WUC) | (r.measurementOff ? TX_DB1_MC : 0);
  db[3] = ((r.displayOrientation & 0x03) << 4) | TX_DB0_LRN | (r.buttonLock ? TX_DB0_BLC : 0) | (r.service & TX_DB0_SER);
}

// Teach-In-Antwort: EEP und Hersteller wie in der Anfrage, DB0 = mit EEP, EEP unterstützt, eingelernt, Antwort.
inline void encodeTeachInResponse(const uint8_t request[4], uint8_t db[4]) {
  memcpy(db, request, 3);
  db[3] = 0xF0;
}

// Zeitplan einer Antwort: frühestens nach der eingestellten Zeit (0 = sofort), nach REPLY_EXPIRE_MS verfallen. Alle Zeiten sind
// millis()-Werte, der Überlauf nach 49 Tagen ist berücksichtigt.
constexpr uint16_t REPLY_DELAY_IMMEDIATE = 0; // so schnell wie möglich
constexpr uint16_t REPLY_DELAY_DEFAULT_MS = 150;
constexpr uint16_t REPLY_DELAY_MIN_MS = 50;
constexpr uint16_t REPLY_DELAY_MAX_MS = 300;
constexpr uint16_t REPLY_EXPIRE_MS = 500;

class ReplyTimer {
public:
  enum class Action : uint8_t { None, Send, Expired };

  void setDelay(uint16_t ms) {
    if (ms != REPLY_DELAY_IMMEDIATE && ms < REPLY_DELAY_MIN_MS)
      ms = REPLY_DELAY_MIN_MS;
    _delay = ms > REPLY_DELAY_MAX_MS ? REPLY_DELAY_MAX_MS : ms;
  }

  // Telegramm empfangen (rxTime = Zeitpunkt der gültigen CRC). Liefert false für eine Repeater-Kopie, also gleiche
  // Daten innerhalb von REPLY_EXPIRE_MS: Der Antrieb hat nur einmal gesendet, der Zeitplan bleibt unverändert.
  bool received(const uint8_t db[4], uint32_t rxTime) {
    if (_seen && rxTime - _rxTime <= REPLY_EXPIRE_MS && memcmp(db, _db, 4) == 0)
      return false;
    memcpy(_db, db, 4);
    _rxTime = rxTime;
    _seen = true;
    _pending = true;
    return true;
  }

  // Zyklisch aufrufen. Send und Expired werden je Telegramm genau einmal geliefert.
  Action poll(uint32_t now) {
    if (!_pending)
      return Action::None;
    const uint32_t elapsed = now - _rxTime;
    if (elapsed < _delay)
      return Action::None;
    _pending = false;
    return elapsed > REPLY_EXPIRE_MS ? Action::Expired : Action::Send;
  }

  void cancel() { _pending = false; }
  bool pending() const { return _pending; }

private:
  uint8_t _db[4] = {0, 0, 0, 0};
  uint32_t _rxTime = 0;
  uint16_t _delay = REPLY_DELAY_DEFAULT_MS;
  bool _seen = false;
  bool _pending = false;
};

} // namespace a52004
