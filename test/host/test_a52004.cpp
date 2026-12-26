// Host-Tests für src/HvacA52004.h, Aufruf: test/host/run.sh
#include "../../src/HvacA52004.h"
#include <initializer_list>
#include <math.h>
#include <stdio.h>

using namespace a52004;
using Action = ReplyTimer::Action;

static int failures = 0, checks = 0;
#define CHECK(cond)                                              \
  do {                                                           \
    checks++;                                                    \
    if (!(cond)) {                                               \
      failures++;                                                \
      printf("FEHLER %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
    }                                                            \
  } while (0)

static bool near(float a, float b) { return fabsf(a - b) < 0.05f; }
static bool same(const uint8_t *db, uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
  return db[0] == a && db[1] == b && db[2] == c && db[3] == d;
}

static void testDecode() {
  { // Messung aus: keine Temperaturen
    const uint8_t db[4] = {0x5E, 0x00, 0x00, 0x88};
    Status s = decode(db);
    CHECK(s.type == Telegram::Data);
    CHECK(s.position == 94);
    CHECK(!s.hasFeed && !s.hasRoom && !s.hasLocalSetpoint);
    CHECK(s.failureCode == 0);
  }
  { // Messung aus, Fehlercode 53
    const uint8_t db[4] = {0x5E, 0x18, 0x35, 0x89};
    Status s = decode(db);
    CHECK(s.position == 94);
    CHECK(!s.hasFeed && !s.hasRoom && !s.hasLocalSetpoint);
    CHECK(s.failureCode == 53);
  }
  { // Messung aktiv
    const uint8_t db[4] = {0x5E, 0x30, 0xBA, 0x08};
    Status s = decode(db);
    CHECK(s.position == 94);
    CHECK(s.hasFeed && near(s.feed, 31.3f));
    CHECK(s.hasRoom && near(s.room, 24.6f));
    CHECK(!s.hasLocalSetpoint);
    CHECK(s.failureCode == 0);
  }
  for (uint8_t mst : {0x00, 0x80}) { // Solltemperatur vom Gerät, unabhängig von der Messung, nie als Vorlauf
    const uint8_t db[4] = {10, 0x99, 0, (uint8_t)(0x0A | mst)};
    Status s = decode(db);
    CHECK(s.hasLocalSetpoint && near(s.localSetpoint, 22.0f));
    CHECK(!s.hasFeed);
    CHECK(s.hasRoom == (mst == 0));
  }
  { // Fehler bei aktiver Messung: Vorlauf ja, Raum nein
    const uint8_t db[4] = {10, 0, 17, 0x09};
    Status s = decode(db);
    CHECK(s.hasFeed && near(s.feed, 20.0f));
    CHECK(!s.hasRoom && s.failureCode == 17);
  }
  { // Grenzwerte
    const uint8_t db[4] = {200, 255, 255, 0x08};
    Status s = decode(db);
    CHECK(s.position == 100);
    CHECK(near(s.feed, 80.0f) && near(s.room, 30.0f));
  }
}

static void testTeachIn() {
  const uint8_t request[4] = {0x80, 0x20, 0x45, 0x80};
  CHECK(decode(request).type == Telegram::TeachIn);
  CHECK(!decode(request).hasFeed && !decode(request).hasRoom);
  uint8_t db[4];
  encodeTeachInResponse(request, db);
  CHECK(same(db, 0x80, 0x20, 0x45, 0xF0));

  const uint8_t noEep[4] = {0, 0, 0, 0};
  CHECK(decode(noEep).type == Telegram::TeachInNoEep);
}

static void testEncode() {
  uint8_t db[4];
  Reply r;
  r.hasValve = true;
  r.valve = 94;
  r.setpointRaw = setpointToRaw(22.0f);
  r.wakeUpCycle = 9;
  encode(r, db);
  CHECK(same(db, 0x5E, 0x99, 0x09, 0x08));

  // Ohne Stellgrösse die Ist-Position, mit Stellgrösse auch echte 0 %
  Reply start;
  start.actualPosition = 94;
  encode(start, db);
  CHECK(db[0] == 94);
  start.hasValve = true;
  encode(start, db);
  CHECK(db[0] == 0);
  start.valve = 255;
  encode(start, db);
  CHECK(db[0] == 100);

  // Kein Feld darf in ein anderes überlaufen
  for (int wuc = 0; wuc < 256; wuc++)
    for (int off = 0; off < 2; off++) {
      Reply w;
      w.wakeUpCycle = wuc;
      w.measurementOff = off;
      encode(w, db);
      CHECK((db[2] & 0x3F) == (wuc & 0x3F));
      CHECK((db[2] & 0xC0) == (off ? 0x40 : 0));
    }
  for (int dso = 0; dso < 4; dso++)
    for (int lock = 0; lock < 2; lock++)
      for (int ser = 0; ser < 4; ser++) {
        Reply w;
        w.displayOrientation = dso;
        w.buttonLock = lock;
        w.service = ser;
        encode(w, db);
        CHECK(db[3] == dso * 16 + 8 + lock * 4 + ser);
      }

  CHECK(setpointToRaw(-5.0f) == 0);
  CHECK(setpointToRaw(10.0f) == 0);
  CHECK(setpointToRaw(20.0f) == 128);
  CHECK(setpointToRaw(22.0f) == 153);
  CHECK(setpointToRaw(29.99f) == 255);
  CHECK(setpointToRaw(30.0f) == 255); // alter Code: Überlauf auf 0
  CHECK(setpointToRaw(45.0f) == 255);
  CHECK(setpointToRaw(NAN) == 0);
}

static void testTimer() {
  const uint8_t a[4] = {0x5E, 0x30, 0xBA, 0x08}, b[4] = {0x5E, 0x30, 0xBB, 0x08};

  // Sollzeit bei verschiedenen Loop-Zeiten, auch über den millis()-Überlauf hinweg
  for (uint32_t start : {1000u, 0xFFFFFFF0u, 0xFFFFFF6Au})
    for (uint32_t step : {1u, 4u, 7u, 30u}) {
      ReplyTimer t;
      CHECK(t.poll(start) == Action::None);
      CHECK(t.received(a, start));
      int sent = 0;
      uint32_t sentAt = 0;
      for (uint32_t ms = 0; ms <= 1200; ms += step)
        if (Action x = t.poll(start + ms); x != Action::None) {
          CHECK(x == Action::Send);
          sent++;
          sentAt = ms;
        }
      CHECK(sent == 1);
      CHECK(sentAt >= 150 && sentAt < 150 + step);
    }

  { // Verfallen: 500 ms noch senden, 501 ms verwerfen, jeweils nur einmal melden
    ReplyTimer t;
    t.received(a, 0);
    CHECK(t.poll(500) == Action::Send);
    ReplyTimer u;
    u.received(a, 0);
    CHECK(u.poll(501) == Action::Expired);
    CHECK(u.poll(502) == Action::None);
  }
  { // Grenzen der Einstellung
    struct { uint16_t set, expect; } cases[] = {{1, 50}, {50, 50}, {200, 200}, {300, 300}, {1000, 300}};
    for (auto &c : cases) {
      ReplyTimer t;
      t.setDelay(c.set);
      t.received(a, 0);
      CHECK(t.poll(c.expect - 1) == Action::None);
      CHECK(t.poll(c.expect) == Action::Send);
    }
  }
  { // So schnell wie möglich: beim ersten Aufruf senden, Verfall und Schutz vor Kopien gelten trotzdem
    ReplyTimer t;
    t.setDelay(REPLY_DELAY_IMMEDIATE);
    CHECK(!t.pending());
    t.received(a, 1000);
    CHECK(t.pending());
    CHECK(t.poll(1000) == Action::Send);
    CHECK(!t.pending());
    CHECK(!t.received(a, 1040));
    CHECK(t.poll(1040) == Action::None);
    t.received(b, 2000);
    CHECK(t.poll(2501) == Action::Expired);
  }
  { // Repeater-Kopien: verschieben nichts und lösen auch nach dem Senden keine zweite Antwort aus
    ReplyTimer t;
    CHECK(t.received(a, 0));
    CHECK(!t.received(a, 40));
    CHECK(t.poll(149) == Action::None);
    CHECK(t.poll(150) == Action::Send);
    CHECK(!t.received(a, 200));
    CHECK(t.poll(450) == Action::None);
  }
  { // Neues Telegramm: andere Daten sofort, gleiche Daten im nächsten Zyklus
    ReplyTimer t;
    t.received(a, 0);
    CHECK(t.received(b, 100));
    CHECK(t.poll(200) == Action::None);
    CHECK(t.poll(250) == Action::Send);
    CHECK(t.received(b, 60000));
    CHECK(t.poll(60150) == Action::Send);
  }
  { // Abbrechen
    ReplyTimer t;
    t.received(a, 0);
    t.cancel();
    CHECK(t.poll(150) == Action::None);
  }
}

int main() {
  testDecode();
  testTeachIn();
  testEncode();
  testTimer();
  printf("%d Prüfungen, %d Fehler\n", checks, failures);
  return failures ? 1 : 0;
}
