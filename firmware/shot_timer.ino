// =====================================================================
//  SHOT TIMER pre M5StickC Plus2
//  Výstrel sa započíta, len keď v rovnakom okamihu príde:
//    1) hlasný zvuk (mikrofón)  AND  2) prudký ráz na zápästí (akcelerometer)
//
//  Ovládanie:
//    A (veľké predné tlačidlo) - štart / zrušiť čakanie / ukončiť meranie
//    B v menu                  - zmena režimu (bez limitu / 1 výstrel / 3 výstrely)
//    B vo výsledkoch           - klik = ďalší výstrel, podržať = späť do menu
//
//  Bluetooth (BLE), zariadenie "ShotTimer":
//    telefón -> M5 (CMD):  START | STOP | MODE 0/1/3 | ACC 0/1 | STATUS
//    M5 -> telefón (EVT):  STATE IDLE/WAIT/RUN/DONE | MODE n | ACC 0/1 | BAT n
//                          SHOT index cas split | MAX mic g | ERR prikaz
//
//  Arduino IDE: doska "M5StickCPlus2" (balík M5Stack)
//  Knižnice: M5Unified, NimBLE-Arduino (od h2zero, verzia 2.x)
// =====================================================================
#include <M5Unified.h>
#include <NimBLEDevice.h>
#include <Preferences.h>   // trvalé nastavenia vo flash pamäti (súčasť ESP32 jadra)

Preferences prefs;

// ===================== NASTAVENIA (tieto budeš ladiť) =====================
bool           useAcc         = false;  // false = len zvuk (test) | true = zvuk + ráz. Mení sa z aplikácie a pamätá si to M5
const uint32_t DELAY_MIN_MS   = 3000;   // najkratšie čakanie pred pípnutím
const uint32_t DELAY_MAX_MS   = 6000;   // najdlhšie čakanie pred pípnutím
const uint16_t BEEP_FREQ      = 4000;   // frekvencia pípnutia v Hz
const uint32_t BEEP_MS        = 250;    // dĺžka pípnutia

const int32_t  MIC_THRESHOLD  = 30000;  // prah hlasitosti (peak-to-peak, 0..65535)
const float    ACC_THRESHOLD  = 3.0f;   // prah spätného rázu v g
const uint32_t PAIR_WINDOW_MS = 60;     // zvuk a ráz musia prísť max. 60 ms od seba
const uint32_t DEAD_TIME_MS   = 100;    // po výstrele ignoruj ozvenu a dokmit ruky
const uint32_t RUN_TIMEOUT_MS = 15000;  // 15 s bez výstrelu = koniec merania
const int      MAX_SHOTS      = 30;

// Režimy: koľko výstrelov sa meria, potom sa meranie samo ukončí (0 = bez limitu)
const int   MODE_LIMIT[] = { 0, 1, 3 };
const char* MODE_NAME[]  = { "bez limitu", "1 vystrel", "3 vystrely" };
const int   MODE_COUNT   = 3;
int modeIdx = 0;

// ===================== MIKROFÓN =====================
const size_t   MIC_LEN    = 64;         // vzoriek v jednom bloku
const uint32_t MIC_RATE   = 16000;      // Hz -> 1 blok = 4 ms
const int      MIC_BUFS   = 3;          // kruhový buffer z 3 blokov
const uint32_t MIC_LAG_MS = 2 * MIC_LEN * 1000 / MIC_RATE;  // spracúvame blok spred 2 krokov = cca 8 ms
int16_t micBuf[MIC_BUFS][MIC_LEN];
int recIdx  = 2;   // do ktorého bloku sa práve nahráva
int procIdx = 0;   // ktorý (už hotový) blok spracúvame

// ===================== STAV PROGRAMU =====================
enum State { IDLE, WAITING, RUNNING, DONE };
State state = IDLE;

uint32_t beepAt    = 0;   // kedy má pípnuť (počas WAITING)
uint32_t t0        = 0;   // okamih pípnutia = nula stopiek
uint32_t lastEvent = 0;   // posledný výstrel alebo štart, kvôli timeoutu
uint32_t lastClock = 0;   // kedy sme naposledy prekreslili bežiaci čas
uint32_t lastBatt  = 0;   // kedy sme naposledy prekreslili batériu
uint32_t shots[MAX_SHOTS];
int shotCount = 0;
int viewIdx   = 0;        // ktorý výstrel ukazujeme vo výsledkoch

// ===================== DETEKCIA =====================
bool micAbove = false, accAbove = false;      // bol signál nad prahom v minulom kroku?
bool micPending = false, accPending = false;  // čaká udalosť na svoju "dvojičku"?
uint32_t micTime = 0, accTime = 0;
uint32_t deadUntil = 0;
float avgX = 0, avgY = 0, avgZ = 0;           // pomalý priemer zrýchlenia (gravitácia + pomalý pohyb ruky)
int32_t maxMic = 0;                           // maximá za meranie, pomôžu nastaviť prahy
float   maxAcc = 0;

// ===================== BLUETOOTH =====================
// Vlastné náhodné UUID. Rovnaké musí mať aj webová stránka.
#define SERVICE_UUID "964b9c20-ceee-417e-8776-b3af195d450d"
#define CMD_UUID     "71c3f70e-32e7-4279-83c9-78e0732dbca3"   // telefón -> M5 (príkazy)
#define EVT_UUID     "d1b6e690-9c1d-4b72-b91e-efbcf7163b70"   // M5 -> telefón (udalosti)

NimBLECharacteristic* evtChar = nullptr;
volatile bool bleConnected = false;
bool lastBleConnected = false;      // kvôli prekresleniu ikonky BT

// Príkaz z telefónu prichádza v BLE vlákne (iné jadro). Tu ho len odložíme
// a spracujeme v loop(), aby sa naraz nekreslilo z dvoch miest.
char bleCmd[24];
volatile bool bleCmdReady = false;

class ServerCB : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer* s, NimBLEConnInfo& info) override {
    bleConnected = true;
  }
  void onDisconnect(NimBLEServer* s, NimBLEConnInfo& info, int reason) override {
    bleConnected = false;
    NimBLEDevice::startAdvertising();   // nech sa dá hneď znova pripojiť
  }
};

class CmdCB : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    NimBLEAttValue v = c->getValue();
    size_t n = v.length();
    if (n > sizeof(bleCmd) - 1) n = sizeof(bleCmd) - 1;
    memcpy(bleCmd, v.c_str(), n);
    // odstráň koncové medzery a nové riadky
    while (n > 0 && (bleCmd[n - 1] == ' ' || bleCmd[n - 1] == '\r' || bleCmd[n - 1] == '\n')) n--;
    bleCmd[n] = '\0';
    bleCmdReady = true;
  }
};

// Pošle správu do telefónu. Jeden BLE paket má max 20 bajtov,
// preto sú správy krátke.
void bleSend(const char* fmt, ...) {
  if (!bleConnected || evtChar == nullptr) return;
  char buf[21];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  size_t len = strlen(buf);
  evtChar->setValue((const uint8_t*)buf, len);   // pre READ, nech vráti poslednú správu
  // Text posielame priamo v notify(). Bez parametra by NimBLE odoslal až
  // neskôr aktuálnu hodnotu a pri viacerých správach rýchlo za sebou by
  // sa prvé prepísali (tak sa stratil STATE pri STATUS).
  if (!evtChar->notify((const uint8_t*)buf, len)) {
    Serial.printf("BLE: nepodarilo sa poslat '%s'\n", buf);
  }
}

void setupBle() {
  NimBLEDevice::init("ShotTimer");
  NimBLEServer* server = NimBLEDevice::createServer();
  server->setCallbacks(new ServerCB());

  NimBLEService* svc = server->createService(SERVICE_UUID);
  NimBLECharacteristic* cmdChar =
      svc->createCharacteristic(CMD_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  cmdChar->setCallbacks(new CmdCB());
  evtChar = svc->createCharacteristic(EVT_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);

  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->enableScanResponse(true);      // meno pôjde do scan response, inak sa vedľa UUID nezmestí
  adv->setName("ShotTimer");
  adv->addServiceUUID(svc->getUUID());
  adv->start();
}

// ---------------------------------------------------------------------
//  Kreslenie (fonty nemajú diakritiku, preto texty bez nej)
//  Displej na šírku: 240 x 135 px
// ---------------------------------------------------------------------

// Batéria vpravo hore. Plus2 nemá čip na meranie batérie, M5Unified
// odhaduje percentá z napätia cez ADC. Pri nabíjaní ukazuje skoro 100 %.
void drawBattery() {
  auto& d = M5.Display;
  int32_t lvl = M5.Power.getBatteryLevel();
  char buf[8];
  if (lvl < 0) snprintf(buf, sizeof(buf), "--%%");
  else         snprintf(buf, sizeof(buf), "%ld%%", (long)lvl);

  d.setFont(&fonts::Font2);
  d.setTextDatum(middle_right);
  d.setTextColor((lvl >= 0 && lvl < 20) ? TFT_RED : TFT_GREEN, TFT_BLACK);
  d.setTextPadding(40);                // prekreslí aj staré znaky pod textom
  d.drawString(buf, 236, 10);
  d.setTextPadding(0);
  d.setTextDatum(middle_center);
  lastBatt = millis();
}

// "BT" modrou, keď je pripojený telefón
void drawBtStatus() {
  auto& d = M5.Display;
  d.setFont(&fonts::Font2);
  d.setTextDatum(middle_center);
  d.setTextColor(bleConnected ? TFT_BLUE : TFT_DARKGREY, TFT_BLACK);
  d.drawString("BT", 170, 10);
  lastBleConnected = bleConnected;
}

// Horný riadok: text vľavo, TEST v strede, BT a batéria vpravo
void drawTopBar(const char* left) {
  auto& d = M5.Display;
  d.setFont(&fonts::Font2);
  d.setTextDatum(middle_left);
  d.setTextColor(TFT_WHITE, TFT_BLACK);
  d.drawString(left, 4, 10);
  if (!useAcc) {
    d.setTextDatum(middle_center);
    d.setTextColor(TFT_RED, TFT_BLACK);
    d.drawString("TEST", 120, 10);
  }
  d.setTextDatum(middle_center);
  drawBtStatus();
  drawBattery();
}

void drawIdle() {
  auto& d = M5.Display;
  char buf[40];
  d.fillScreen(TFT_BLACK);
  drawTopBar(MODE_NAME[modeIdx]);
  d.setTextColor(TFT_WHITE, TFT_BLACK);
  d.setFont(&fonts::Font4);
  d.drawString("SHOT TIMER", 120, 55);
  d.setFont(&fonts::Font2);
  d.drawString("A = start   B = rezim", 120, 95);
  d.setTextColor(TFT_DARKGREY, TFT_BLACK);
  if (useAcc) snprintf(buf, sizeof(buf), "mic > %ld   acc > %.1f g", (long)MIC_THRESHOLD, ACC_THRESHOLD);
  else         snprintf(buf, sizeof(buf), "mic > %ld   (len zvuk)", (long)MIC_THRESHOLD);
  d.drawString(buf, 120, 122);
}

void drawWaiting() {
  auto& d = M5.Display;
  d.fillScreen(TFT_ORANGE);
  d.setTextColor(TFT_BLACK, TFT_ORANGE);
  d.setFont(&fonts::Font4);
  d.drawString("PRIPRAV SA", 120, 55);
  d.setFont(&fonts::Font2);
  d.drawString("A = zrusit", 120, 100);
}

// Malý bežiaci čas dole. Kreslí sa len kúsok textu, trvá to zlomok ms,
// takže mikrofón kvôli tomu nič nezmešká.
void drawClock(uint32_t now) {
  auto& d = M5.Display;
  char buf[16];
  snprintf(buf, sizeof(buf), "%.1f s", (now - t0) / 1000.0f);
  d.setFont(&fonts::Font2);
  d.setTextColor(TFT_DARKGREY, TFT_BLACK);
  d.setTextPadding(100);
  d.drawString(buf, 120, 124);
  d.setTextPadding(0);
  lastClock = now;
}

// Celá obrazovka počas merania. Prekreslenie celej plochy trvá pár ms,
// preto sa volá len počas pípnutia alebo hneď po výstrele (beží DEAD_TIME).
void drawRunning() {
  auto& d = M5.Display;
  char buf[24];
  d.fillScreen(TFT_BLACK);

  int limit = MODE_LIMIT[modeIdx];
  if (limit > 0) snprintf(buf, sizeof(buf), "Vystrel %d / %d", shotCount, limit);
  else           snprintf(buf, sizeof(buf), "Vystrel %d", shotCount);
  d.setFont(&fonts::Font2);
  d.setTextColor(TFT_GREEN, TFT_BLACK);
  d.drawString(buf, 120, 10);

  // veľký čas posledného výstrelu (7-segmentový font, len číslice)
  float last = (shotCount > 0) ? shots[shotCount - 1] / 1000.0f : 0.0f;
  snprintf(buf, sizeof(buf), "%.2f", last);
  d.setFont(&fonts::Font7);
  d.setTextColor(shotCount > 0 ? TFT_WHITE : TFT_DARKGREY, TFT_BLACK);
  d.drawString(buf, 120, 58);

  if (shotCount >= 2) {
    snprintf(buf, sizeof(buf), "split %.2f", (shots[shotCount - 1] - shots[shotCount - 2]) / 1000.0f);
    d.setFont(&fonts::Font2);
    d.setTextColor(TFT_WHITE, TFT_BLACK);
    d.drawString(buf, 120, 100);
  }
  drawClock(millis());
}

void drawDone() {
  auto& d = M5.Display;
  char buf[40];
  d.fillScreen(TFT_BLACK);

  if (shotCount == 0) {
    drawTopBar("Ziadny vystrel");
  } else {
    snprintf(buf, sizeof(buf), "Vystrel %d / %d", viewIdx + 1, shotCount);
    drawTopBar(buf);

    d.setFont(&fonts::Font7);
    d.setTextColor(TFT_WHITE, TFT_BLACK);
    snprintf(buf, sizeof(buf), "%.2f", shots[viewIdx] / 1000.0f);
    d.drawString(buf, 120, 58);

    d.setFont(&fonts::Font2);
    if (viewIdx > 0) snprintf(buf, sizeof(buf), "split %.2f", (shots[viewIdx] - shots[viewIdx - 1]) / 1000.0f);
    else             snprintf(buf, sizeof(buf), "prvy vystrel");
    d.drawString(buf, 120, 98);
  }

  d.setFont(&fonts::Font2);
  d.setTextColor(TFT_DARKGREY, TFT_BLACK);
  snprintf(buf, sizeof(buf), "max mic %ld   max %.1f g", (long)maxMic, maxAcc);
  d.drawString(buf, 120, 122);
}

// ---------------------------------------------------------------------
//  Bzučiak a mikrofón nemôžu bežať naraz, preto ich prepíname
// ---------------------------------------------------------------------
void switchToMic() {
  M5.Speaker.end();
  memset(micBuf, 0, sizeof(micBuf));   // nech tam nezostane zvuk z minulého merania
  recIdx = 2;
  procIdx = 0;
  M5.Mic.begin();
}

void switchToSpeaker() {
  while (M5.Mic.isRecording()) delay(1);
  M5.Mic.end();
  M5.Speaker.begin();
  M5.Speaker.setVolume(255);
}

void beepBlocking(uint16_t freq, uint32_t ms) {
  M5.Speaker.tone(freq, ms);
  while (M5.Speaker.isPlaying()) delay(1);
}

// ---------------------------------------------------------------------
//  Štart merania = pípnutie
// ---------------------------------------------------------------------
void startRun() {
  t0 = millis();                       // stopky bežia od začiatku pípnutia
  M5.Speaker.tone(BEEP_FREQ, BEEP_MS);

  shotCount = 0;
  micPending = accPending = false;
  micAbove = accAbove = false;
  maxMic = 0;
  maxAcc = 0;
  state = RUNNING;
  drawRunning();                       // kreslíme, kým pípa
  bleSend("STATE RUN");

  while (M5.Speaker.isPlaying()) delay(1);
  switchToMic();

  // východzí priemer zrýchlenia = aktuálna poloha ruky
  M5.Imu.update();
  auto d = M5.Imu.getImuData();
  avgX = d.accel.x;
  avgY = d.accel.y;
  avgZ = d.accel.z;

  deadUntil = millis() + 60;           // ignoruj rozbeh mikrofónu
  lastEvent = millis();
}

void stopRun() {
  switchToSpeaker();
  state = DONE;
  viewIdx = (shotCount > 0) ? shotCount - 1 : 0;   // najprv ukáž posledný výstrel = celkový čas
  bleSend("MAX %ld %.1f", (long)maxMic, maxAcc);
  bleSend("BAT %ld", (long)M5.Power.getBatteryLevel());
  bleSend("STATE DONE");

  Serial.println("---- VYSLEDKY ----");
  for (int i = 0; i < shotCount; i++) {
    float split = (i == 0) ? 0 : (shots[i] - shots[i - 1]) / 1000.0f;
    Serial.printf("%2d: %6.2f s   split %.2f\n", i + 1, shots[i] / 1000.0f, split);
  }
  Serial.printf("max mic %ld, max acc %.2f g\n", (long)maxMic, maxAcc);

  beepBlocking(2000, 80);              // dve krátke pípnutia = koniec
  delay(80);
  beepBlocking(2000, 80);
  drawDone();
}

void registerShot(uint32_t t) {
  shots[shotCount++] = t - t0;
  micPending = accPending = false;
  deadUntil = t + DEAD_TIME_MS;
  lastEvent = millis();
  Serial.printf("VYSTREL %d: %.2f s\n", shotCount, (t - t0) / 1000.0f);
  float split = (shotCount >= 2) ? (shots[shotCount - 1] - shots[shotCount - 2]) / 1000.0f : 0.0f;
  bleSend("SHOT %d %.2f %.2f", shotCount, shots[shotCount - 1] / 1000.0f, split);
  drawRunning();

  int limit = MODE_LIMIT[modeIdx];
  if (shotCount >= MAX_SHOTS || (limit > 0 && shotCount >= limit)) stopRun();
}

// ---------------------------------------------------------------------
//  Meranie - volá sa stále dokola počas RUNNING
// ---------------------------------------------------------------------
void runLoop() {
  // --- 1) MIKROFÓN ---
  // record() je asynchrónny: zaradí blok na nahrávanie a my medzitým
  // spracujeme blok, ktorý sa nahral pred 2 krokmi. Keď je fronta plná,
  // record() počká, takže slučka beží v tempe cca 1 blok = 4 ms.
  if (M5.Mic.record(micBuf[recIdx], MIC_LEN, MIC_RATE)) {
    int16_t mn = INT16_MAX, mx = INT16_MIN;
    for (size_t i = 0; i < MIC_LEN; i++) {
      int16_t s = micBuf[procIdx][i];
      if (s < mn) mn = s;
      if (s > mx) mx = s;
    }
    int32_t pp = (int32_t)mx - mn;     // peak-to-peak = "hlasitosť" bloku
    if (pp > maxMic) maxMic = pp;

    bool above = pp > MIC_THRESHOLD;
    uint32_t t = millis() - MIC_LAG_MS;   // odhad, kedy zvuk naozaj prišiel
    if (above && !micAbove && t >= deadUntil) {   // reagujeme len na nábeh
      micPending = true;
      micTime = t;
      Serial.printf("  zvuk  pp=%ld\n", (long)pp);
    }
    micAbove = above;

    recIdx  = (recIdx + 1) % MIC_BUFS;
    procIdx = (procIdx + 1) % MIC_BUFS;
  }

  // --- 2) AKCELEROMETER ---
  if (M5.Imu.update()) {
    auto d = M5.Imu.getImuData();
    // odchýlka od pomalého priemeru = len náhla zmena, gravitácia vypadne
    float dx = d.accel.x - avgX;
    float dy = d.accel.y - avgY;
    float dz = d.accel.z - avgZ;
    float g = sqrtf(dx * dx + dy * dy + dz * dz);
    avgX += 0.05f * dx;                // priemer sa pomaly prispôsobuje polohe ruky
    avgY += 0.05f * dy;
    avgZ += 0.05f * dz;
    if (g > maxAcc) maxAcc = g;

    bool above = g > ACC_THRESHOLD;
    uint32_t t = millis();
    if (above && !accAbove && t >= deadUntil) {
      accPending = true;
      accTime = t;
      Serial.printf("  raz   %.2f g\n", g);
    }
    accAbove = above;
  }

  uint32_t now = millis();

  // --- 3) PÁROVANIE: zvuk + ráz blízko seba = výstrel ---
  if (!useAcc && micPending) {        // testovací režim: stačí samotný zvuk
    registerShot(micTime);
    return;
  }
  if (micPending && accPending) {
    int32_t diff = (int32_t)(accTime - micTime);
    if (abs(diff) <= (int32_t)PAIR_WINDOW_MS) {
      registerShot(accTime);           // čas berieme z akcelerometra, nemá buffer
      return;
    }
  }

  // --- 4) Staré "polovičné" udalosti zahodíme ---
  const uint32_t EXPIRE_MS = PAIR_WINDOW_MS + MIC_LAG_MS + 20;
  if (micPending && now - micTime > EXPIRE_MS) {
    micPending = false;
    Serial.println("  -> len zvuk (sused?), ignorujem");
  }
  if (accPending && now - accTime > EXPIRE_MS) {
    accPending = false;
    if (useAcc) Serial.println("  -> len raz (pohyb ruky?), ignorujem");
  }

  // --- 5) Bežiaci čas každých 100 ms ---
  if (now - lastClock >= 100) drawClock(now);

  // --- 6) Koniec merania ---
  if (M5.BtnA.wasPressed() || now - lastEvent > RUN_TIMEOUT_MS) {
    stopRun();
  }
}

// ---------------------------------------------------------------------
//  Akcie, ktoré vie spustiť tlačidlo aj telefón
// ---------------------------------------------------------------------
void startDrill() {
  beepBlocking(1500, 40);              // krátke potvrdenie
  beepAt = millis() + random(DELAY_MIN_MS, DELAY_MAX_MS + 1);
  state = WAITING;
  drawWaiting();
  bleSend("STATE WAIT");
}

void goIdle() {
  state = IDLE;
  drawIdle();
  bleSend("STATE IDLE");
}

void setMode(int idx) {
  modeIdx = idx;
  state = IDLE;                        // zmena režimu vždy vráti do menu
  drawIdle();
  bleSend("MODE %d", MODE_LIMIT[modeIdx]);
}

// Zapnutie / vypnutie akcelerometra. Uloží sa do flash, takže platí aj po reštarte.
void setAcc(bool on) {
  useAcc = on;
  prefs.putBool("acc", on);
  if (state == IDLE) drawIdle();       // obnov nápis TEST a prahy na displeji
  else if (state == DONE) drawDone();
  bleSend("ACC %d", useAcc ? 1 : 0);
}

void sendStatus() {
  const char* names[] = { "IDLE", "WAIT", "RUN", "DONE" };
  bleSend("STATE %s", names[state]);
  bleSend("MODE %d", MODE_LIMIT[modeIdx]);
  bleSend("ACC %d", useAcc ? 1 : 0);
  bleSend("BAT %ld", (long)M5.Power.getBatteryLevel());
}

void handleBleCmd() {
  if (!bleCmdReady) return;
  bleCmdReady = false;
  Serial.printf("BLE prikaz: %s\n", bleCmd);

  if (strcmp(bleCmd, "START") == 0) {
    if (state == IDLE || state == DONE) startDrill();
  } else if (strcmp(bleCmd, "STOP") == 0) {
    if (state == WAITING) goIdle();
    else if (state == RUNNING) stopRun();
  } else if (strncmp(bleCmd, "MODE ", 5) == 0) {
    int limit = atoi(bleCmd + 5);
    if (state == IDLE || state == DONE) {
      for (int i = 0; i < MODE_COUNT; i++) {
        if (MODE_LIMIT[i] == limit) setMode(i);
      }
    }
  } else if (strncmp(bleCmd, "ACC ", 4) == 0) {
    if (state == IDLE || state == DONE) setAcc(atoi(bleCmd + 4) != 0);   // počas merania sa nemení
  } else if (strcmp(bleCmd, "STATUS") == 0) {
    sendStatus();
  } else {
    bleSend("ERR %s", bleCmd);
  }
}

// ---------------------------------------------------------------------
void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);                       // spustí aj Serial na 115200
  M5.Display.setRotation(1);           // ak máš displej hore nohami, daj 3
  M5.Display.setTextDatum(middle_center);
  M5.Speaker.setVolume(255);
  prefs.begin("shottimer", false);     // "priečinok" pre naše nastavenia
  useAcc = prefs.getBool("acc", useAcc);   // ak ešte nie je uložené, platí hodnota zhora
  setupBle();
  drawIdle();
}

void loop() {
  M5.update();                         // načíta stav tlačidiel
  handleBleCmd();                      // príkaz z telefónu, ak nejaký prišiel
  uint32_t now = millis();

  switch (state) {
    case IDLE:
    case DONE:
      if (M5.BtnA.wasPressed()) {
        startDrill();
      } else if (state == IDLE && M5.BtnB.wasClicked()) {
        setMode((modeIdx + 1) % MODE_COUNT);           // zmena režimu
      } else if (state == DONE && M5.BtnB.wasClicked() && shotCount > 0) {
        viewIdx = (viewIdx + 1) % shotCount;           // ďalší výstrel
        drawDone();
      } else if (state == DONE && M5.BtnB.wasHold()) {
        goIdle();                                      // späť do menu
      }
      if (bleConnected != lastBleConnected) drawBtStatus();   // telefón sa pripojil / odpojil
      if (now - lastBatt > 60000) drawBattery();       // batériu na displeji obnov raz za minútu
      // do telefónu batéria ide len pri STATUS a po skončení merania
      delay(5);
      break;

    case WAITING:
      if (M5.BtnA.wasPressed()) {      // zrušenie
        goIdle();
      } else if (now >= beepAt) {
        startRun();
      }
      delay(1);
      break;

    case RUNNING:
      runLoop();
      break;
  }
}
