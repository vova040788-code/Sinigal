// ============================================================
//  Синигал — контроллер ректификации NodeMCU / Wemos D1 mini  v2.7
//  Пины: D1 ТЭН D2 Разогрев D5 Клапан(НО) D6 Вода(НО)
//        D4 1-Wire (3x DS18B20, подтяжка 4.7к на 3.3В)
//        D7 АКТИВНАЯ пищалка через транзистор NPN
//  Экран «Управление»: сверху колонна, ниже — ход процесса
//  со встроенной живой панелью параметров.
// ============================================================
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ESP8266mDNS.h>
#include <EEPROM.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <ArduinoOTA.h>

#define PIN_HEAT   5    // D1
#define PIN_RAZG   4    // D2
#define PIN_VALVE  14   // D5
#define PIN_WATER  12   // D6
#define PIN_OW     2    // D4
#define PIN_BUZZ   13   // D7

const char* FW_VERSION = "2.7";

String buildDate() {
  const char* d = __DATE__;
  char mon[4]; memcpy(mon, d, 3); mon[3] = 0;
  const char* ms = "JanFebMarAprMayJunJulAugSepOctNovDec";
  const char* f = strstr(ms, mon);
  int mi = f ? (int)((f - ms) / 3 + 1) : 1;
  char b[16];
  snprintf(b, sizeof(b), "%02d.%02d.%04d", atoi(d + 4), mi, atoi(d + 7));
  return String(b);
}

const char* WIFI_SSID = "Taptygin";
const char* WIFI_PASS = "0407vova";
const char* AP_NAME = "Sinigal";
const char* AP_PASS = "sinigal1234";

ESP8266WebServer server(80);
OneWire oneWire(PIN_OW);
DallasTemperature ds(&oneWire);

enum St { ST_IDLE = 0, ST_RAZG = 1, ST_STAB = 2, ST_TIMER = 3, ST_WAIT = 4,
  ST_HEADS = 5, ST_BODY = 6, ST_FIN = 7, ST_EMERG = 8};
const char* stNames[9] = {
  "Ожидание", "Разогрев", "Работа на себя (подбор температуры)",
  "Работа на себя (отсчёт времени)", "Ожидание команды Отбор Голов",
  "Отбор Голов", "Отбор Тела", "Отбор Закончен", "Авария"};

struct Cfg {
  float cubeEndTemp, waterOnTemp, stabTol;
  int stabHoldMin, stabMin;
  float bodyCutTemp, hyst;
  int maxTrips;
  int heatOffMin, waterOffDelaySec;
  float tsaEmerg, tsaWarn;
  uint16_t headOpenSec, headCloseSec, bodyOpenSec, bodyCloseSec;
  uint8_t sndOnBuzzer, sndOnWeb, lostEmerg, autoWater, autoFlow, flowMode;
  uint8_t buzzTone;
  uint8_t sigOn[10], sigCount[10], sigLong[10];
  uint8_t aCube[8], aTsarga[8], aTsa[8];
  uint32_t magic;
  uint8_t rHeat, rRazg, rValve, rWater;
  uint8_t demo;
  uint8_t staticIp;
  uint8_t ip[4], gw[4], mask[4];
};
const uint32_t CFG_MAGIC = 0x52454B56;
Cfg cfg;

int buzzFreq() { return 300 + cfg.buzzTone*20; }
void setBuzzFreq(int hz) {
  if (hz < 300)hz = 300; if (hz > 5400)hz = 5400;
  cfg.buzzTone =(uint8_t)((hz - 300) / 20);
}

void setDefaults() {
  memset(&cfg, 0, sizeof(cfg));
  cfg.cubeEndTemp = 78.5; cfg.waterOnTemp = 70.0; cfg.stabTol = 0.3;
  cfg.stabHoldMin = 3; cfg.stabMin = 30;
  cfg.bodyCutTemp = 79.0; cfg.hyst = 0.4; cfg.maxTrips = 3;
  cfg.heatOffMin = 15; cfg.waterOffDelaySec = 60; cfg.tsaEmerg = 60.0;
  cfg.tsaWarn = 55.0;
  cfg.headOpenSec = 10; cfg.headCloseSec = 5;
  cfg.bodyOpenSec = 10; cfg.bodyCloseSec = 5;
  cfg.sndOnBuzzer = 1; cfg.sndOnWeb = 1; cfg.lostEmerg = 0;
  cfg.autoWater = 0; cfg.autoFlow = 0; cfg.flowMode = 0; setBuzzFreq(2500);
  for (int k = 0; k < 10; k++) { cfg.sigOn[k] = 1; cfg.sigCount[k] = 1; cfg.sigLong[k] = 0; }
  cfg.sigCount[6] = 3; cfg.sigLong[6] = 1;
  cfg.sigCount[7] = 5; cfg.sigLong[7] = 1;
  cfg.sigCount[8] = 3;
  cfg.rHeat = 1; cfg.rRazg = 0; cfg.rValve = 0; cfg.rWater = 0;
  cfg.demo = 0;
  cfg.staticIp = 0;
  cfg.ip[0]=192; cfg.ip[1]=168; cfg.ip[2]=1; cfg.ip[3]=50;
  cfg.gw[0]=192; cfg.gw[1]=168; cfg.gw[2]=1; cfg.gw[3]=1;
  cfg.mask[0]=255; cfg.mask[1]=255; cfg.mask[2]=255; cfg.mask[3]=0;
  cfg.magic = CFG_MAGIC;
}
void saveCfg() { EEPROM.put(0, cfg); EEPROM.commit(); }
void loadCfg() {
  EEPROM.get(0, cfg);
  if (cfg.magic != CFG_MAGIC) { setDefaults(); saveCfg(); }
  if (cfg.demo > 1)cfg.demo = 0;
  if (cfg.flowMode > 1)cfg.flowMode = 0;
  if (cfg.headOpenSec < 1 || cfg.headOpenSec > 600)cfg.headOpenSec = 10;
  if (cfg.headCloseSec < 1 || cfg.headCloseSec > 600)cfg.headCloseSec = 5;
  if (cfg.bodyOpenSec < 1 || cfg.bodyOpenSec > 600)cfg.bodyOpenSec = 10;
  if (cfg.bodyCloseSec < 1 || cfg.bodyCloseSec > 600)cfg.bodyCloseSec = 5;
  if (!(cfg.tsaWarn > 20 && cfg.tsaWarn < cfg.tsaEmerg))cfg.tsaWarn = 55.0;
  if (cfg.staticIp > 1)cfg.staticIp = 0;
  if (cfg.ip[0] == 0 || cfg.ip[0] == 255) {
    cfg.ip[0]=192; cfg.ip[1]=168; cfg.ip[2]=1; cfg.ip[3]=50;
    cfg.gw[0]=192; cfg.gw[1]=168; cfg.gw[2]=1; cfg.gw[3]=1;
    cfg.mask[0]=255; cfg.mask[1]=255; cfg.mask[2]=255; cfg.mask[3]=0;
    cfg.staticIp = 0;
  }
  if (cfg.gw[0] == 0 || cfg.gw[0] == 255) {
    cfg.gw[0]=cfg.ip[0]; cfg.gw[1]=cfg.ip[1]; cfg.gw[2]=cfg.ip[2]; cfg.gw[3]=1;
  }
  bool maskBad = (cfg.mask[0]==0&&cfg.mask[1]==0&&cfg.mask[2]==0&&cfg.mask[3]==0) ||
                 (cfg.mask[0]==255&&cfg.mask[1]==255&&cfg.mask[2]==255&&cfg.mask[3]==255);
  if (maskBad) { cfg.mask[0]=255; cfg.mask[1]=255; cfg.mask[2]=255; cfg.mask[3]=0; }
}

// ---------- Состояние ----------
uint8_t sc = ST_IDLE, emR = 0;
bool heat = false, razg = false, valve = false, water = false;
float tCube = 20, tTsarga = 20, tTsa = 22;
bool sOk[3] = {false, false, false}, sEver[3] = {false, false, false};
uint32_t lostAt[3] = {0, 0, 0};
uint32_t procSec = 0, opSec = 0; uint8_t lastSc = 255;
bool frozen = false;
float stabTemp = -127;
float stabSpread = -1; uint32_t stabAge = 0; uint8_t timerBadSec = 0;
uint32_t plateauStart = 0; bool plateauOn = false;
struct Smp { uint32_t s; float t; };
Smp smps[32]; uint8_t sHead = 0, sCnt = 0; int sampleAcc = 0;
uint32_t timerSec = 0, waitSec = 0; bool waitWarn = false;
int trips = 0; uint32_t finSec = 0; bool heatStopped = false;
bool valveBeforeLoss = false, tsargaLost = false;
uint32_t emWaterStart = 0, lastAlarmMs = 0, lastLostBeep = 0;
bool emWaterRun = false;
bool apMode = false;
bool tsaWarnFired = false;
bool waterWarn = false;
uint32_t pulseMsLeft = 0;
uint32_t rebootAt = 0;

void applyOutputs() {
  bool h = heat, r = razg;
  if (cfg.demo && sc >= 1 && sc <= 7) { h = false; r = false; }
  digitalWrite(PIN_HEAT, h ?(cfg.rHeat ?HIGH:LOW):(cfg.rHeat ?LOW:HIGH));
  digitalWrite(PIN_RAZG, r ?(cfg.rRazg?LOW:HIGH):(cfg.rRazg?HIGH:LOW));
  digitalWrite(PIN_VALVE, valve?(cfg.rValve?LOW:HIGH):(cfg.rValve?HIGH:LOW));
  digitalWrite(PIN_WATER, water?(cfg.rWater?LOW:HIGH):(cfg.rWater?HIGH:LOW));
}

bool valveLocked() { return cfg.flowMode == 0 && sc != ST_BODY; }

#define BUZZ_INVERT 1
void buzzOn()  { if (cfg.sndOnBuzzer) digitalWrite(PIN_BUZZ, BUZZ_INVERT ? LOW : HIGH); }
void buzzOff() { digitalWrite(PIN_BUZZ, BUZZ_INVERT ? HIGH : LOW); }

void pulseSync() {
  if (cfg.flowMode != 1)return;
  bool body =(sc == ST_BODY);
  pulseMsLeft =(valve ?(body ? cfg.bodyOpenSec : cfg.headOpenSec)
                     :(body ? cfg.bodyCloseSec : cfg.headCloseSec))*1000UL;
}
void pulseUpdate(uint32_t dtMs, bool body) {
  if (!sOk[1]) { if (valve)valve = false; return; }
  uint32_t op =(body ? cfg.bodyOpenSec : cfg.headOpenSec)*1000UL;
  uint32_t cl =(body ? cfg.bodyCloseSec : cfg.headCloseSec)*1000UL;
  if (valve) {
    if (pulseMsLeft > dtMs) { pulseMsLeft -= dtMs; return; }
    valve = false; pulseMsLeft = cl;
  } else {
    if (pulseMsLeft > dtMs) { pulseMsLeft -= dtMs; return; }
    if (!body || tTsarga <= cfg.bodyCutTemp - cfg.hyst) {
      valve = true; pulseMsLeft = op;
    } else pulseMsLeft = 0;
  }
}

bool buzzActive = false, buzzPhase = false;
uint8_t buzzRemain = 0; int buzzOnMs = 300, buzzOffMs = 200;
uint32_t buzzT = 0;
uint8_t curSig = 255; uint32_t curSigAt = 0; uint16_t sigSeq = 0;

void startBeeps(uint8_t n, int on, int off) {
  if (!n)return;
  buzzRemain = n; buzzOnMs = on; buzzOffMs = off;
  buzzPhase = true; buzzActive = true; buzzT = millis();
  buzzOn();
}
void buzzerTask() {
  if (waterWarn) {
    if (!buzzActive || buzzRemain != 255) {
      buzzActive = true; buzzPhase = true; buzzRemain = 255;
      buzzOnMs = 600; buzzOffMs = 400; buzzT = millis();
      buzzOn();
    }
    uint32_t now = millis(), dt = now - buzzT;
    if (buzzPhase) {
      if (dt >=(uint32_t)buzzOnMs) { buzzOff(); buzzPhase = false; buzzT = now; }
    } else if (dt >=(uint32_t)buzzOffMs) {
      buzzPhase = true; buzzT = now; buzzOn();
    }
    return;
  }
  if (buzzActive && buzzRemain == 255) { buzzActive = false; buzzPhase = false; buzzOff(); }
  if (!buzzActive)return;
  uint32_t now = millis(), dt = now - buzzT;
  if (buzzPhase) {
    if (dt >=(uint32_t)buzzOnMs) {
      buzzOff(); buzzPhase = false; buzzT = now;
      if (--buzzRemain == 0)buzzActive = false;
    }
  } else if (dt >=(uint32_t)buzzOffMs) {
    buzzPhase = true; buzzT = now; buzzOn();
  }
}
void playSig(int id) {
  if (id < 0 || id > 9 || !cfg.sigOn[id])return;
  curSig =(uint8_t)id; curSigAt = millis(); sigSeq++;
  startBeeps(cfg.sigCount[id], cfg.sigLong[id]?1000:300, cfg.sigLong[id]?400:200);
}

uint8_t devAddrs[8][8]; uint8_t devCount = 0;
uint32_t lastReq = 0; bool pend = false; uint32_t pendAt = 0;
uint32_t lastDisc = 0;

void discoverSensors() {
  devCount = 0;
  oneWire.reset_search();
  uint8_t a[8];
  while (devCount < 8 && oneWire.search(a)) {
    if (OneWire::crc8(a, 7) == a[7]) { memcpy(devAddrs[devCount], a, 8); devCount++; }
  }
  ds.begin();
}
bool addrOnBus(const uint8_t*a) {
  for (int i = 0; i <(int)devCount; i++)if (!memcmp(devAddrs[i], a, 8))return true;
  return false;
}
bool addrZero(const uint8_t*a) { for (int i = 0; i < 8; i++)if (a[i])return false; return true; }
void sensorAddr(int which, uint8_t* out) {
  const uint8_t*p =(which == 0)?cfg.aCube:(which == 1?cfg.aTsarga:cfg.aTsa);
  if (addrZero(p)) {
    memset(out, 0, 8);
    if (which <(int)devCount)memcpy(out, devAddrs[which], 8);
  } else memcpy(out, p, 8);
}
void pollSensors() {
  uint32_t now = millis();
  if (now - lastDisc > 30000) {
    lastDisc = now; uint8_t a[8]; bool need = false;
    for (int i = 0; i < 3; i++) { sensorAddr(i, a); if (a[0] && !addrOnBus(a))need = true; }
    if (need)discoverSensors();
  }
  if (!pend) {
    if (now - lastReq > 2000) { ds.requestTemperatures(); pend = true; pendAt = now; lastReq = now; }
    return;
  }
  if (now - pendAt < 800)return;
  pend = false;
  if (cfg.demo && sc >= 1 && sc <= 7)return;
  uint8_t a[8];
  for (int i = 0; i < 3; i++) {
    sensorAddr(i, a);
    float t = -127; bool found = false;
    if (a[0] && addrOnBus(a)) { found = true; t = ds.getTempC(a); }
    bool ok = found && t >-100 && t < 150;
    if (ok) { sOk[i] = true; sEver[i] = true;
      if (i == 0)tCube = t; else if (i == 1)tTsarga = t; else tTsa = t;}
    else sOk[i] = false;
  }
}

void resetStab() { sCnt = 0; sHead = 0; stabTemp = -127; sampleAcc = 0;
  stabSpread = -1; stabAge = 0; timerBadSec = 0;
  plateauStart = 0; plateauOn = false; }
void pushSample() { smps[sHead].s = procSec; smps[sHead].t = tTsarga;
  sHead =(sHead + 1) % 32; if (sCnt < 32)sCnt++;}

void checkStability() {
  stabSpread = -1; stabAge = 0;
  if (sCnt < 2)return;
  uint32_t win =(uint32_t)cfg.stabHoldMin*60;
  const uint32_t LOOK = 30;
  float newest = smps[(sHead + 31) % 32].t;
  float ref = newest; bool haveRef = false;
  for (uint8_t i = 0; i < sCnt; i++) {
    uint8_t idx =(sHead + 32 - sCnt + i) % 32;
    uint32_t age = procSec - smps[idx].s;
    if (age >= LOOK) { ref = smps[idx].t; haveRef = true; }
  }
  bool drifting = haveRef && (fabs(newest - ref) > cfg.stabTol);
  if (drifting || !haveRef) { plateauOn = false; plateauStart = 0; return; }
  if (!plateauOn) { plateauOn = true; plateauStart = procSec; }
  uint32_t held = procSec - plateauStart;
  stabAge = held > win ? win : held;
  float mn = 1e9, mx = -1e9; uint8_t used = 0;
  for (uint8_t i = 0; i < sCnt; i++) {
    uint8_t idx =(sHead + 32 - sCnt + i) % 32;
    if (smps[idx].s < plateauStart)continue;
    if (procSec - smps[idx].s > win)continue;
    float t = smps[idx].t;
    if (t<mn)mn = t; if (t>mx)mx = t; used++;
  }
  if (used < 2)return;
  stabSpread = mx - mn;
  if (stabAge < win)return;
  if (stabSpread <= cfg.stabTol*2) {
    stabTemp = tTsarga; playSig(2); timerSec = 0; timerBadSec = 0; sc = ST_TIMER;
  }
}

float demoStab = 0;
float clampf(float v, float lo, float hi) { return v<lo?lo:(v>hi?hi:v); }

void demoSimulate() {
  switch (sc) {
    case ST_RAZG:
      tCube = 20.0f +(cfg.cubeEndTemp - 20.0f)*procSec / 180.0f;
      if (tCube>cfg.cubeEndTemp)tCube = cfg.cubeEndTemp;
      tTsarga = clampf(tCube - 8.0f, 20.0f, 68.0f);
      tTsa = tTsarga + 3.0f;
      break;
    case ST_STAB:
      if (demoStab == 0)demoStab = cfg.bodyCutTemp - 3.0f;
      tTsarga +=(demoStab - tTsarga)*0.02f + 0.06f*sin(procSec*0.7f);
      tTsa = tTsarga + 3.0f;
      break;
    case ST_TIMER:
      tTsarga = stabTemp + 0.1f*sin(procSec*0.3f);
      tTsa = tTsarga + 3.0f;
      break;
    case ST_WAIT:
      tTsarga = stabTemp - 1.5f + 0.05f*sin(procSec*0.5f);
      tTsa = tTsarga + 3.0f;
      break;
    case ST_HEADS:
      if (tTsarga<cfg.bodyCutTemp + 3.0f)tTsarga += 0.03f;
      tTsa = tTsarga + 3.0f;
      break;
    case ST_BODY:
      if (valve) { tTsarga += 0.09f;
        if (tTsarga>cfg.bodyCutTemp + 2.0f)tTsarga = cfg.bodyCutTemp + 2.0f;}
      else if (tTsarga > 20.0f)tTsarga -= 0.06f;
      tTsa = tTsarga + 3.0f;
      break;
    case ST_FIN:
      if (tCube > 25.0f)tCube -= 0.05f;
      if (tTsarga > 20.0f)tTsarga -= 0.08f;
      tTsa = tTsarga + 3.0f;
      break;
  }
}

void emergency(uint8_t r) {
  if (sc == ST_EMERG)return;
  heat = false; razg = false; valve = false; water = true;
  emWaterRun = true; emWaterStart = millis(); emR = r; sc = ST_EMERG;
  lastAlarmMs = millis();
  pulseMsLeft = 0; waterWarn = false;
  playSig(r == 1?7:8);
}
void doStart() {
  if (sc != ST_IDLE)return;
  trips = 0; frozen = false; resetStab(); demoStab = 0;
  procSec = 0; opSec = 0; lastSc = ST_RAZG;
  sEver[0] = sEver[1] = sEver[2] = true;
  lostAt[0] = lostAt[1] = lostAt[2] = 0;
  tsargaLost = false;
  tsaWarnFired = false;
  pulseMsLeft = 0;
  heat = true; razg = true;
  playSig(0); sc = ST_RAZG;
}
void doStop() {
  heat = razg = valve = false;
  if (sc != ST_EMERG)water = false;
  sc = ST_IDLE; emR = 0; resetStab();
  pulseMsLeft = 0; waterWarn = false;
  buzzActive = false; buzzOff();
}
void resetEmerg() {
  if (sc != ST_EMERG)return;
  heat = razg = valve = false;
  water = false; emWaterRun = false;
  sc = ST_IDLE; emR = 0; resetStab();
  pulseMsLeft = 0; waterWarn = false;
  buzzActive = false; buzzOff();
}
void cmdOtbor() {
  if (sc == ST_WAIT) {
    playSig(4);
    if (cfg.flowMode == 0) valve = false;
    else valve = true;
    sc = ST_HEADS; pulseSync();
  }
  else if (sc == ST_HEADS) {
    playSig(5);
    if (!cfg.autoFlow) {
      cfg.bodyCutTemp = roundf((tTsarga + cfg.hyst)*10) / 10.0f;
      saveCfg();
    }
    sc = ST_BODY;
    if (cfg.flowMode == 0 && sOk[1]) valve = true;
    pulseSync();
  }
}
void finishBody() {
  valve = false; playSig(6); finSec = 0; heatStopped = false; sc = ST_FIN;
  pulseMsLeft = 0;
}
void nextOp() {
  switch (sc) {
    case ST_IDLE: doStart(); break;
    case ST_RAZG: razg = false; resetStab(); playSig(1); sc = ST_STAB; break;
    case ST_STAB: case ST_TIMER:
      stabTemp = tTsarga; playSig(3); waitSec = 0; waitWarn = false; sc = ST_WAIT; break;
    case ST_WAIT: case ST_HEADS: cmdOtbor(); break;
    case ST_BODY: finishBody(); break;
  }
}
void handleCmdArg(const String&d) {
  if (sc == ST_EMERG && d != "reset" && d != "stop" && d != "reboot")return;
  if (d == "next")nextOp();
  else if (d == "stop")doStop();
  else if (d == "valve") { if (!valveLocked()) { valve = !valve; pulseSync(); } }
  else if (d == "valveW") { water = !water; if (water)waterWarn = false; }
  else if (d == "beep") {
    curSig = 10; curSigAt = millis(); sigSeq++;
    startBeeps(2, 300, 200);
  } else if (d == "reset")resetEmerg();
  else if (d == "reboot") { if (sc == ST_IDLE || sc == ST_EMERG) rebootAt = millis() + 1200; }
}

void logicSecond() {
  uint32_t now = millis();
  if (cfg.demo && sc >= 1 && sc <= 7) {
    sOk[0] = sOk[1] = sOk[2] = true;
    sEver[0] = sEver[1] = sEver[2] = true;
    lostAt[0] = lostAt[1] = lostAt[2] = 0;
    demoSimulate();
  }
  for (int i = 0; i < 3; i++) {
    if (!sOk[i] && sEver[i]) { if (!lostAt[i])lostAt[i] = now; }
    else lostAt[i] = 0;
  }
  bool anyLost = false;
  for (int i = 0; i < 3; i++)if (!sOk[i] && sEver[i] && now - lostAt[i] > 2000)anyLost = true;
  if (anyLost && now - lastLostBeep > 10000) { playSig(8); lastLostBeep = now; }
  bool active =(sc >= 1 && sc <= 7);

  if (active && !cfg.autoWater && !water && sOk[0] && tCube >= cfg.waterOnTemp)
    waterWarn = true;
  if (water || cfg.autoWater || !active)waterWarn = false;
  if (active && !cfg.demo && sOk[2]) {
    if (tTsa >= cfg.tsaEmerg) { emergency(1); active = false; }
    else if (tTsa >= cfg.tsaWarn && !tsaWarnFired) { tsaWarnFired = true; playSig(7); }
  }
  if (!sOk[2] || (sOk[2] && tTsa < cfg.tsaWarn - 1.0f))tsaWarnFired = false;
  if (cfg.lostEmerg && active && sc != ST_EMERG) {
    if (!sOk[0] && sEver[0] && now - lostAt[0] > 30000) { emergency(3); active = false; }
    else if (!sOk[2] && sEver[2] && now - lostAt[2] > 30000) { emergency(2); active = false; }
  }
  if (cfg.autoWater && active && sc != ST_EMERG && sOk[0] && !water && tCube >= cfg.waterOnTemp)
    water = true;
  switch (sc) {
    case ST_RAZG:
      if (sOk[0] && tCube >= cfg.cubeEndTemp) {
        razg = false; resetStab();
        if (cfg.sigOn[9])playSig(9); else playSig(1);
        sc = ST_STAB;
      }
      break;
    case ST_STAB:
      if (!sOk[1])break;
      if (++sampleAcc >= 15) { sampleAcc = 0; pushSample(); }
      checkStability();
      break;
    case ST_TIMER:
      if (!sOk[1]) { resetStab(); sc = ST_STAB; break; }
      if (fabs(tTsarga - stabTemp) > cfg.stabTol*2) {
        if (++timerBadSec >= 30) { resetStab(); sc = ST_STAB; break; }
      } else timerBadSec = 0;
      timerSec++;
      if (timerSec >= cfg.stabMin*60) { playSig(3); waitSec = 0; waitWarn = false; sc = ST_WAIT; }
      break;
    case ST_WAIT:
      if (cfg.autoFlow) { cmdOtbor(); break; }
      waitSec++;
      if (!waitWarn && waitSec >= 600) { waitWarn = true; startBeeps(2, 300, 300); }
      break;
    case ST_HEADS:
      if (cfg.autoFlow && sOk[1] && tTsarga >= cfg.bodyCutTemp) { cmdOtbor(); break; }
      if (!sOk[1]) {
        if (now - lostAt[1] > 2000 && !tsargaLost) {
          valveBeforeLoss = valve; valve = false; tsargaLost = true;}
      } else if (tsargaLost) { valve = valveBeforeLoss; tsargaLost = false; pulseSync(); }
      break;
    case ST_BODY:
      if (!sOk[1]) { if (valve)valve = false; break; }
      if (valve) {
        if (tTsarga >= cfg.bodyCutTemp) {
          valve = false; trips++;
          if (cfg.flowMode == 1)pulseMsLeft =(uint32_t)cfg.bodyCloseSec*1000UL;
          if (trips >= cfg.maxTrips)finishBody();
        }
      } else if (cfg.flowMode == 0) {
        if (trips < cfg.maxTrips && tTsarga <= cfg.bodyCutTemp - cfg.hyst)valve = true;
      }
      break;
    case ST_FIN:
      finSec++;
      if (!heatStopped && finSec >=(uint32_t)cfg.heatOffMin*60) {
        heat = false; razg = false; heatStopped = true;}
      if (heatStopped && water && finSec >=(uint32_t)cfg.heatOffMin*60 + cfg.waterOffDelaySec) {
        water = false; frozen = true;}
      break;
  }

  if (emWaterRun && water && (now - emWaterStart >= 30000)) { water = false; emWaterRun = false; }

  if (sc == ST_EMERG && !buzzActive && now - lastAlarmMs > 8000) {
    lastAlarmMs = now; playSig(emR == 1?7:8);}
  if (active) {
    procSec++;
    if (sc != lastSc) { opSec = 0; lastSc = sc; }
    opSec++;
  }
}

// ================= ВСТРАЕННАЯ СТРАНИЦА (P1) =================
const char P1[] PROGMEM = R"rawliteral(<!DOCTYPE html><html lang="ru"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>Синигал</title>
<link rel="manifest" href="/manifest.json">
<link rel="icon" type="image/svg+xml" href="/icon.svg">
<link rel="apple-touch-icon" href="/icon.svg">
<meta name="theme-color" content="#0f1420" id="metaTheme">
<meta name="mobile-web-app-capable" content="yes">
<meta name="apple-mobile-web-app-capable" content="yes">
<meta name="apple-mobile-web-app-status-bar-style" content="black-translucent">
<meta name="apple-mobile-web-app-title" content="Синигал">
<style>
:root{
--bg:#0f1420;--glowA:rgba(184,115,51,.14);--glowB:rgba(53,196,232,.10);
--barBg:rgba(15,20,32,.93);--surface:#1b2334;--surface2:#1e2739;--field:#141b2b;
--line:#2a3650;--line2:#374563;--text:#e8ecf4;--text2:#8fa3c8;--text3:#5e6c87;--text4:#46536b;
--acc:#b87333;--acc2:#e8a33d;--acc3:#ffd24d;--onAcc:#0f1420;
--ok:#2ecc71;--warn:#ffb020;--danger:#ff4136;--info:#35c4e8;--okText:#9fd8b4;--chipOff:#2a3650;
}
*{box-sizing:border-box}
html{scrollbar-color:var(--acc) var(--field);scrollbar-width:thin}
::-webkit-scrollbar{width:10px;height:10px}
::-webkit-scrollbar-track{background:var(--field);border-radius:8px}
::-webkit-scrollbar-thumb{background:linear-gradient(var(--acc),var(--acc2));border-radius:8px;border:2px solid var(--field)}
::-webkit-scrollbar-thumb:hover{background:linear-gradient(var(--acc2),var(--acc3))}
body{font-family:Arial,Helvetica,sans-serif;background:var(--bg);color:var(--text);margin:0;text-align:center;
background-image:radial-gradient(120% 70% at 88% -10%,var(--glowA),transparent 60%),
radial-gradient(90% 60% at -8% 108%,var(--glowB),transparent 60%);
background-attachment:fixed;-webkit-text-size-adjust:100%;transition:background-color .35s,color .35s}
#errBox{display:none;position:fixed;top:0;left:0;right:0;background:#7a1010;color:#fff;
font-size:12px;padding:6px 10px;text-align:left;z-index:99;white-space:pre-wrap}
.tabs{position:sticky;top:0;z-index:40;display:flex;justify-content:center;gap:6px;
padding:calc(10px + env(safe-area-inset-top)) calc(10px + env(safe-area-inset-right)) 0 calc(10px + env(safe-area-inset-left));
background:var(--barBg);backdrop-filter:blur(10px);border-bottom:1px solid var(--line)}
.tabs a{padding:9px 22px;border-radius:10px 10px 0 0;background:var(--surface);color:var(--text2);text-decoration:none;font-size:15px;cursor:pointer;transition:.2s}
.tabs a.act{background:var(--surface2);color:var(--text);font-weight:bold;box-shadow:inset 0 2px 0 var(--acc2)}
.wrap{max-width:1180px;margin:0 auto;
padding:8px calc(12px + env(safe-area-inset-right)) calc(26px + env(safe-area-inset-bottom)) calc(12px + env(safe-area-inset-left))}
.hidden{display:none!important}
.card{background:linear-gradient(160deg,var(--surface),var(--surface2));border:1px solid var(--line);
border-radius:14px;padding:12px;margin:10px 0;transition:background .35s,border-color .35s}
@keyframes blinkr{0%,100%{opacity:1}50%{opacity:.15}}
.blink{animation:blinkr 1s infinite}
@keyframes flowm{to{stroke-dashoffset:-28}}
svg{width:100%;max-width:560px}
#flow{opacity:0;stroke-dasharray:6 8;transition:stroke .3s}
#flow.on{opacity:1;animation:flowm .7s linear infinite}
#flow.on.slow{animation-duration:1.4s}
#wIn,#wOut{opacity:.35;stroke-dasharray:6 8}
#wIn.on,#wOut.on{opacity:1;animation:flowm .7s linear infinite}
#cupLiquid,#cupSheen{transition:fill .35s}
#cupSurface{transition:stroke .35s}
@keyframes bubm{0%{transform:translate(0,6px);opacity:0}12%{opacity:.5}85%{opacity:.5}
100%{transform:translate(var(--dx,0px),-90px);opacity:0}}
@keyframes rainm{0%{transform:translateY(0);opacity:0}15%{opacity:.9}100%{transform:translateY(40px);opacity:0}}
@keyframes cbubm{0%{transform:translateY(4px);opacity:0}12%{opacity:.85}100%{transform:translateY(-46px);opacity:0}}
#bubbles circle{opacity:0;animation:bubm var(--d,2.4s) linear var(--dl,0s) infinite;animation-play-state:paused}
#bubbles.bubOn circle{animation-play-state:running}
#rain ellipse{opacity:0;animation:rainm var(--d,.9s) linear var(--dl,0s) infinite;animation-play-state:paused}
#rain.rainOn ellipse{animation-play-state:running}
#cubeBubbles circle{opacity:0;animation:cbubm var(--d,2.2s) linear var(--dl,0s) infinite;animation-play-state:paused}
#cubeBubbles.cubOn circle{animation-play-state:running}
/* ---- верхний блок: колонна ---- */
#pgMain{display:flex;flex-direction:column;gap:12px;max-width:940px}
#pgMain>.card,#pgMain>#iosHint{margin:0}
#cardScheme{padding:14px 12px 12px}
#cardScheme svg{max-width:470px}
.temps{display:grid;grid-template-columns:repeat(3,1fr);gap:8px;margin-top:10px}
.temp{position:relative;overflow:hidden;background:var(--field);border:1px solid var(--line);
border-radius:12px;padding:10px 8px;text-align:center}
.temp::before{content:"";position:absolute;left:0;top:0;bottom:0;width:3px;background:var(--tc)}
.temp .tl{font-size:10px;letter-spacing:.9px;text-transform:uppercase;color:var(--text3)}
.temp .tv{font-size:23px;font-weight:bold;font-family:monospace;color:var(--tc);margin-top:2px;line-height:1.15}
.temp .tu{font-size:10px;color:var(--text3)}
.temp.lost .tv{color:var(--danger);animation:blinkr 1s infinite}
.chips{display:grid;grid-template-columns:repeat(4,1fr);gap:7px;margin-top:8px}
.chip{display:flex;align-items:center;justify-content:center;gap:6px;border:1px solid var(--line);
border-radius:10px;background:var(--field);color:var(--text3);font-size:11.5px;font-weight:bold;padding:8px 3px;transition:.25s}
.chip i{width:7px;height:7px;border-radius:50%;background:currentColor;opacity:.45;flex:0 0 auto}
.chip.on{color:var(--onAcc);border-color:transparent;background:var(--cc);box-shadow:0 0 14px -3px var(--cc)}
.chip.on i{opacity:1;background:rgba(0,0,0,.45)}
/* ---- нижний блок: ход процесса ---- */
.proc-head{display:flex;align-items:center;gap:10px}
.state{flex:1;font-size:20px;font-weight:bold;color:var(--acc3);text-align:left;line-height:1.2}
.state.err{color:var(--danger)}
.pill{font-size:10px;font-weight:bold;letter-spacing:1px;color:var(--acc3);border:1px solid var(--acc2);
padding:3px 8px;border-radius:6px;flex:0 0 auto}
.barwrap{display:flex;align-items:center;gap:10px;margin-top:10px}
.bar{flex:1;height:8px;background:var(--field);border-radius:4px;overflow:hidden}
.bar>div{height:100%;background:linear-gradient(90deg,var(--acc),var(--acc2),var(--acc3));width:0%;transition:width .4s}
.barwrap b{font-size:12px;font-family:monospace;color:var(--acc3);min-width:40px;text-align:right}
.meta3{display:grid;grid-template-columns:repeat(3,1fr);gap:8px;margin-top:10px}
.meta3 div{background:var(--field);border:1px solid var(--line);border-radius:10px;padding:8px 10px;text-align:left}
.meta3 span{display:block;font-size:10px;letter-spacing:.7px;text-transform:uppercase;color:var(--text3)}
.meta3 b{font-size:15px;font-family:monospace;color:var(--text)}
.btngrid{display:grid;grid-template-columns:1fr 1.35fr 1fr;gap:8px;margin-top:12px}
.btn{padding:15px 10px;border:1px solid var(--line);border-radius:10px;font-size:16px;
background:var(--surface2);color:var(--text);cursor:pointer;transition:.15s;font-family:inherit}
.btn:active{transform:scale(.97)}
.btn.dis{opacity:.35;pointer-events:none}
@keyframes errb{0%,100%{box-shadow:0 0 0 3px var(--danger)}50%{box-shadow:0 0 0 1px transparent}}
.btn.err{background:var(--danger);color:#fff;font-weight:bold;animation:errb 1s infinite;border-color:transparent}
.btn.next{background:linear-gradient(135deg,var(--acc),var(--acc2));color:var(--onAcc);font-weight:bold;border-color:transparent}
.info{margin-top:12px;color:var(--okText);font-size:14px;line-height:1.7;text-align:left}
.info .lost{color:var(--danger);font-weight:bold}
/* ---- живая панель параметров внутри хода процесса ---- */
.rail{margin-top:14px;padding-top:12px;border-top:1px solid var(--line)}
.rail-cap{font-size:10.5px;letter-spacing:1.1px;text-transform:uppercase;color:var(--text3);text-align:left;margin-bottom:9px}
.qgrid{display:grid;grid-template-columns:repeat(4,1fr);gap:8px}
.qt{border:1px solid var(--line);border-radius:11px;background:var(--field);color:var(--text2);
padding:11px 4px;font-size:19px;cursor:pointer;display:flex;flex-direction:column;align-items:center;gap:4px;transition:.18s;font-family:inherit}
.qt span{font-size:11px;font-weight:bold}
.qt:active{transform:scale(.95)}
.qt.on{border-color:var(--qc,var(--acc2));color:var(--text);background:var(--surface2);box-shadow:0 0 10px rgba(232,163,61,.18)}
.qt.dis{opacity:.4}
.segs{display:flex;margin-top:8px;border:1px solid var(--line);border-radius:10px;overflow:hidden;background:var(--field)}
.segs button{flex:1;border:0;background:transparent;color:var(--text2);padding:10px;font-size:13px;
font-weight:bold;cursor:pointer;font-family:inherit;transition:.18s}
.segs button.on{background:linear-gradient(135deg,var(--acc),var(--acc2));color:var(--onAcc)}
.steps{display:grid;gap:8px;margin-top:8px}
.step{display:flex;flex-direction:column;align-items:flex-start;gap:7px;
background:var(--field);border:1px solid var(--line);border-radius:10px;padding:9px 10px}
.step>span{font-size:11.5px;color:var(--text2);text-align:left}
.step>div{display:flex;align-items:center;justify-content:space-between;gap:8px;width:100%}
.step button{width:36px;height:36px;border:1px solid var(--line);border-radius:9px;background:var(--surface2);
color:var(--acc3);font-size:18px;font-weight:bold;cursor:pointer;line-height:1;font-family:inherit}
.step button:active{transform:scale(.92)}
.step b{font-size:16px;color:var(--acc3);font-family:monospace}
.sliders{display:grid;gap:10px;margin-top:12px}
.sl-top{display:flex;justify-content:space-between;align-items:baseline;font-size:11.5px;color:var(--text2);gap:8px}
.sl-top b{font-family:monospace;color:var(--acc3);font-size:13px}
input[type=range]{-webkit-appearance:none;appearance:none;width:100%;height:24px;background:transparent;margin:2px 0 0;cursor:pointer}
input[type=range]::-webkit-slider-runnable-track{height:6px;border-radius:4px;
background:linear-gradient(90deg,var(--acc) var(--fill,50%),var(--line) var(--fill,50%))}
input[type=range]::-webkit-slider-thumb{-webkit-appearance:none;width:18px;height:18px;margin-top:-6px;border-radius:50%;
background:radial-gradient(circle at 35% 35%,var(--acc3),var(--acc));border:2px solid var(--bg)}
input[type=range]::-moz-range-track{height:6px;border-radius:4px;background:var(--line)}
input[type=range]::-moz-range-progress{height:6px;border-radius:4px;background:var(--acc)}
input[type=range]::-moz-range-thumb{width:16px;height:16px;border-radius:50%;background:var(--acc2);border:2px solid var(--bg)}
.rail-act{display:grid;grid-template-columns:repeat(3,1fr);gap:8px;margin-top:12px}
.rail-act .tbtn{margin:0;text-align:center;padding:11px 6px}
/* ---- прочее ---- */
.note{margin-top:10px;font-size:12px;color:var(--text2);line-height:1.5;text-align:left}
.card h3{margin:0 0 6px;font-size:15px;color:var(--text2);border-bottom:1px solid var(--line);padding-bottom:8px;text-align:left}
label{display:block;margin-top:12px;font-size:13px;color:var(--text);text-align:left}
input[type=number],input[type=text],select{width:100%;padding:11px;margin-top:4px;border:1px solid var(--line);
border-radius:8px;font-size:15px;background:var(--field);color:var(--text);transition:border-color .2s}
input[type=number]:focus,input[type=text]:focus,select:focus{outline:none;border-color:var(--acc2)}
input[type=checkbox]{width:auto;accent-color:var(--acc2)}
.chk{display:flex;align-items:center;gap:8px;font-size:14px;color:var(--text);margin-top:12px;text-align:left}
.sigrow{margin-top:10px;padding-top:8px;border-top:1px solid var(--line)}
.sigrow:first-of-type{border-top:0;padding-top:0;margin-top:0}
.signame{font-size:13px;color:var(--text);text-align:left}
.sigctl{display:flex;gap:6px;align-items:center;margin-top:4px;flex-wrap:wrap}
.sigctl input[type=number]{width:64px;margin:0}
.sigctl select{width:110px;margin:0;padding:8px}
.tbtn{margin-top:4px;padding:9px 12px;border:1px solid var(--line);border-radius:8px;background:var(--surface2);
color:var(--acc3);font-size:12px;cursor:pointer;transition:.15s;font-family:inherit}
.tbtn:active{transform:scale(.95)}
.tbtn:hover{border-color:var(--acc2)}
button.save{margin-top:18px;padding:15px 26px;border:0;border-radius:10px;
background:linear-gradient(135deg,#2ecc71,#27ae60);font-size:16px;font-weight:bold;width:100%;color:#0f1420;cursor:pointer;font-family:inherit}
a.dl{display:block;margin-top:12px;padding:15px;border-radius:10px;text-align:center;
text-decoration:none;font-size:16px;font-weight:bold;color:#0f1420;background:linear-gradient(135deg,#2ecc71,#27ae60)}
a.dl:active{transform:scale(.98)}
.approw{display:flex;gap:8px;flex-wrap:wrap;margin-top:10px}
.approw .tbtn{flex:1;min-width:150px;text-align:center;padding:12px}
.hint{position:relative;overflow:hidden;background:var(--surface);border:1px solid var(--info);
border-radius:14px;padding:12px;margin:10px 0;text-align:left;font-size:13px;color:var(--text2);line-height:1.6}
.hint::before{content:"";position:absolute;inset:0;background:var(--info);opacity:.10;pointer-events:none}
.hint>*{position:relative}
.hint b{color:var(--text)}
.hint .x{float:right;border:0;background:transparent;color:var(--text3);font-size:20px;cursor:pointer;line-height:1;padding:0 2px}
table{width:100%;border-collapse:collapse;font-size:13px}
td{padding:6px 4px;border-bottom:1px solid var(--line);color:var(--text);text-align:left}
td.pin{color:var(--acc3);font-weight:bold;white-space:nowrap}
td.nt{color:var(--text2);font-size:12px}
ul{margin:6px 0 0;padding-left:18px;text-align:left;font-size:13px;color:var(--text);line-height:1.6}
ul b{color:var(--acc3)}
.warn{color:var(--warn)}
#saveMsg{color:var(--ok);font-size:13px;margin-top:8px;min-height:16px}
.fwver{max-width:1180px;margin:0 auto;padding:6px 12px 22px;font-size:11px;color:var(--text3);letter-spacing:.4px;text-align:center}
/* ---- сворачиваемые цветные карточки настроек ---- */
.setbar{display:flex;align-items:center;gap:8px;flex-wrap:wrap}
.setbar .tbtn{margin:0}
.setbar .cnt{flex:1;text-align:left;font-size:12px;color:var(--text2)}
.card.set{padding:0;overflow:hidden;border-left:3px solid var(--sc)}
.set-head{position:relative;width:100%;display:flex;align-items:center;gap:10px;
padding:13px 12px;border:0;background:transparent;color:var(--text);cursor:pointer;text-align:left;font-family:inherit}
.set-head::before{content:"";position:absolute;inset:0;background:var(--sc);opacity:.10;transition:opacity .2s}
.set-head:hover::before{opacity:.17}
.set-head>*{position:relative}
.set-ico{width:32px;height:32px;flex:0 0 auto;border-radius:9px;display:grid;place-items:center;
font-size:16px;background:var(--sc);color:#0f1420;box-shadow:0 2px 10px rgba(0,0,0,.28)}
.set-ttl{flex:1;min-width:0;font-size:14.5px;font-weight:bold;line-height:1.25}
.set-sum{font-size:11.5px;color:var(--text2);font-family:monospace;text-align:right;max-width:46%}
.set-chev{width:20px;flex:0 0 auto;color:var(--sc);font-size:14px;transition:transform .3s}
.card.set.open .set-chev{transform:rotate(180deg)}
.set-body{max-height:0;overflow:hidden;transition:max-height .32s ease}
.set-in{padding:4px 12px 14px}
.set-in>.note:first-child{margin-top:6px}
/* ---- палитры ---- */
.themes{display:grid;grid-template-columns:repeat(4,1fr);gap:8px;margin-top:10px}
.th{position:relative;border:1px solid var(--line);border-radius:12px;background:var(--field);
padding:8px 6px 9px;cursor:pointer;color:var(--text2);font-size:11px;font-weight:bold;
display:flex;flex-direction:column;align-items:center;gap:7px;transition:.18s;font-family:inherit}
.th:active{transform:scale(.95)}
.th i{display:block;width:100%;height:26px;border-radius:7px;border:1px solid rgba(128,128,128,.35)}
.th.on{border-color:var(--acc2);color:var(--text);box-shadow:0 0 0 1px var(--acc2) inset}
.th.on::after{content:"✓";position:absolute;top:5px;right:7px;font-size:11px;color:var(--acc3)}
.bgrow{display:flex;align-items:center;gap:10px;margin-top:12px;flex-wrap:wrap}
.bgrow label{margin:0;flex:1;min-width:130px}
.bgrow input[type=color]{width:56px;height:40px;padding:0;border:1px solid var(--line);
border-radius:10px;background:var(--field);cursor:pointer}
.bgrow .tbtn{margin:0}
/* ---- экспорт ---- */
.scrim{position:fixed;inset:0;background:rgba(4,6,10,.72);backdrop-filter:blur(3px);z-index:90}
.sheet{position:fixed;left:50%;bottom:0;transform:translateX(-50%);width:100%;max-width:640px;z-index:91;
background:linear-gradient(180deg,var(--surface2),var(--surface));border:1px solid var(--line2);border-bottom:0;
border-radius:20px 20px 0 0;padding:16px 16px calc(20px + env(safe-area-inset-bottom));text-align:left}
.sheet h3{margin:0 0 8px;font-size:15px;color:var(--text);border-bottom:1px solid var(--line);padding-bottom:8px}
.sheet textarea{width:100%;height:200px;margin-top:10px;padding:10px;border:1px solid var(--line);
border-radius:10px;background:var(--field);color:var(--text);font-family:monospace;font-size:11.5px;resize:vertical}
@media(min-width:640px){
 .steps{grid-template-columns:repeat(3,1fr)}
 .sliders{grid-template-columns:repeat(3,1fr)}
 .state{font-size:23px}
 .info{font-size:15px}
 #cardScheme svg{max-width:520px}
}
@media(min-width:900px){
 .wrap{padding-top:14px}
 #pgSet>form{display:grid;grid-template-columns:1fr 1fr;gap:14px;align-items:start}
 #pgSet>form>.card{margin:0}
 #pgSet>form>.setbar,#pgSet>form>button.save,#pgSet>form>#saveMsg{grid-column:1/-1}
 #pgSch{display:grid;grid-template-columns:1fr 1fr;gap:14px;align-items:start}
 #pgSch>.card{margin:0}
 #pgSch>#cardApp{grid-column:1/-1}
 .themes{grid-template-columns:repeat(8,1fr)}
}
body.light .set-ico{color:#fff}
body.light #svgCube{fill:#0f7a43}
body.light #svgTsar{fill:#a85a00}
body.light #svgTsa{fill:#c0261c}
body.light #svgStab{fill:#8a5c00}
body.light #svgWork{fill:#23201c}
body.light #procTime{fill:#2c6b4a}
</style></head><body>
<div id="errBox"></div>
<div class="tabs">
<a class="act" id="tabMain" onclick="setTab('main')">Управление</a>
<a id="tabSet" onclick="setTab('set')">Настройки</a>
<a id="tabSch" onclick="setTab('sch')">Схема</a>
</div>
<div id="pgMain" class="wrap">
<div class="hint hidden" id="iosHint">
  <button class="x" onclick="this.parentNode.classList.add('hidden')">×</button>
  <b>Полный экран на iPad / iPhone</b><br>
  Safari не даёт произвольной странице переходить в полный экран. Нажмите
  <b>Поделиться</b> → <b>На экран «Домой»</b> → <b>Добавить</b>. Запуск с иконки
  откроет Синигал без панелей браузера. На Android-планшете кнопка «Экран»
  работает сразу; если она не срабатывает — отключите в меню Chrome «Версия для ПК».
</div>

<div class="card" id="cardScheme">
<svg viewBox="0 0 300 300">
  <defs>
    <pattern id="spn" width="6" height="6" patternUnits="userSpaceOnUse">
      <path d="M0 6 L6 0 M0 0 L6 6" stroke="#6f8090" stroke-width="1.2"/>
    </pattern>
    <clipPath id="cupClip">
      <path d="M216 218 V262 Q216 272 226 272 H236 Q246 272 246 262 V218"/>
    </clipPath>
    <clipPath id="colClip"><rect x="143.5" y="98" width="13" height="88"/></clipPath>
    <clipPath id="dioClip"><rect x="144" y="61" width="12" height="36" rx="2"/></clipPath>
    <clipPath id="cubeClip"><rect x="101" y="193" width="98" height="79"/></clipPath>
    <linearGradient id="cupGlass" x1="0" y1="0" x2="1" y2="0">
      <stop offset="0" stop-color="#ffffff" stop-opacity=".16"/>
      <stop offset=".35" stop-color="#ffffff" stop-opacity="0"/>
      <stop offset=".8" stop-color="#ffffff" stop-opacity="0"/>
      <stop offset="1" stop-color="#ffffff" stop-opacity=".10"/>
    </linearGradient>
  </defs>
  <path d="M141 34 Q141 30 145 30 H155 Q159 30 159 34 V186 H141 Z" fill="#4a5568" stroke="#8899aa"/>
  <rect x="143" y="98" width="14" height="88" fill="url(#spn)"/>
  <rect x="143" y="60" width="14" height="38" rx="2" fill="#1e2a3d" stroke="#8899aa" stroke-width="1"/>
  <g id="bubbles" clip-path="url(#colClip)"></g>
  <g id="rain" clip-path="url(#dioClip)"></g>
  <line x1="150" y1="30" x2="150" y2="57" stroke="#8899aa" stroke-width="2"/>
  <path d="M143 33 a7 3 0 1 1 14 0 a7 3 0 1 1 -14 0" fill="none" stroke="#8899aa" stroke-width="1.5"/>
  <path d="M143 40 a7 3 0 1 1 14 0 a7 3 0 1 1 -14 0" fill="none" stroke="#8899aa" stroke-width="1.5"/>
  <path d="M143 47 a7 3 0 1 1 14 0 a7 3 0 1 1 -14 0" fill="none" stroke="#8899aa" stroke-width="1.5"/>
  <path d="M159 95 H178" stroke="#8a97a5" stroke-opacity="0.35"
        stroke-width="3.5" stroke-linecap="butt" fill="none"/>
  <g id="valveBtn" style="cursor:pointer" onclick="cmd('valve')">
    <rect x="170" y="78" width="36" height="34" fill="transparent"/>
    <g id="valveDot">
      <path d="M178 86 L187 95 L178 104 Z" stroke="#333" stroke-width="1"/>
      <path d="M196 86 L187 95 L196 104 Z" stroke="#333" stroke-width="1"/>
    </g>
  </g>
  <text id="valveCntTop" x="188" y="72" fill="#b18cff" font-size="12"
        text-anchor="middle" style="display:none">0</text>
  <text id="valveCntBot" x="188" y="124" fill="#b18cff" font-size="12"
        text-anchor="middle" style="display:none">0</text>
  <path d="M196 95 H222 Q231 95 231 104 V220"
        stroke="#8a97a5" stroke-opacity="0.35" stroke-width="3.5"
        fill="none" stroke-linecap="round"/>
  <path id="flow" d="M196 95 H222 Q231 95 231 104 V220" stroke="#ffd24d" stroke-width="2" fill="none"/>
  <path d="M216 218 V262 Q216 272 226 272 H236 Q246 272 246 262 V218"
        fill="#3a86c8" fill-opacity="0.25" stroke="#8899aa" stroke-width="1.5"/>
  <path d="M216 218 Q211 215 212 211 L216 214" fill="none" stroke="#8899aa" stroke-width="1.5"/>
  <g clip-path="url(#cupClip)">
    <path id="cupLiquid" d="" fill="#ffd24d" fill-opacity="0.78"/>
    <path id="cupSheen" d="" fill="#ffffff" fill-opacity="0.11"/>
    <ellipse id="cupRipple1" cx="231" cy="272" rx="0" ry="0"
             fill="none" stroke="#ffffff" stroke-width="0.55" stroke-opacity="0"/>
    <ellipse id="cupRipple2" cx="231" cy="272" rx="0" ry="0"
             fill="none" stroke="#ffffff" stroke-width="0.45" stroke-opacity="0"/>
    <path id="cupSurface" d="" fill="none" stroke="#fff0b8"
          stroke-width="0.9" stroke-opacity="0.85" stroke-linecap="round"/>
    <rect x="216" y="212" width="30" height="62" fill="url(#cupGlass)"/>
  </g>
  <g stroke="#8fa3c8" stroke-width="1">
    <line x1="218" y1="234" x2="228" y2="234"/>
    <line x1="218" y1="248" x2="228" y2="248"/>
    <line x1="218" y1="262" x2="228" y2="262"/>
  </g>
  <g font-size="6" fill="#8fa3c8" text-anchor="start">
    <text x="231" y="236">0.6</text>
    <text x="231" y="250">0.4</text>
    <text x="231" y="264">0.2</text>
  </g>
  <text id="cupStage" x="231" y="212" fill="#8fa3c8" font-size="7"
        text-anchor="middle" style="display:none">головы</text>
  <path d="M94 188 Q150 176 206 188 V193 H94 Z" fill="#4a5568" stroke="#8899aa"/>
  <rect x="100" y="193" width="100" height="79" fill="#4a5568" stroke="#8899aa"/>
  <rect x="104" y="214" width="92" height="54" rx="8" fill="#5aa9e6" fill-opacity="0.5"/>
  <g id="cubeBubbles" clip-path="url(#cubeClip)"></g>
  <g id="ten1" fill="none">
    <path d="M200 244 H152 q-10 0 -10 8 t10 8 H200"
          stroke-width="5" stroke-linecap="round"/>
    <rect x="200" y="240" width="6" height="24" fill="#8B5A2B" stroke="#8899aa" stroke-width="1"/>
  </g>
  <g id="ten2" fill="none">
    <path d="M200 244 H152 q-10 0 -10 8 t10 8 H200"
          stroke-width="1.5" stroke-linecap="round"/>
  </g>
  <text x="150" y="210" fill="#2ecc71" font-size="15" text-anchor="middle" id="svgCube">--</text>
  <text id="procTime" x="150" y="290" fill="#9fd8b4" font-size="11"
        text-anchor="middle">Время процесса: --   Время операции: --</text>
  <line id="wIn"  x1="285" y1="33"  x2="159" y2="33"  stroke="#3a4a5a" stroke-width="3"/>
  <line id="wOut" x1="159" y1="49"  x2="285" y2="49"  stroke="#3a4a5a" stroke-width="3"/>
  <g id="wValveBtn" style="cursor:pointer" onclick="cmd('valveW')">
    <rect x="240" y="18" width="30" height="30" fill="transparent"/>
    <g id="wValveDot">
      <path d="M246 24 L255 33 L246 42 Z" stroke="#333" stroke-width="1"/>
      <path d="M264 24 L255 33 L264 42 Z" stroke="#333" stroke-width="1"/>
    </g>
  </g>
  <text id="waterWarnTxt" x="255" y="13" fill="#ff4136" font-size="9"
        text-anchor="middle" class="blink" style="display:none">Включи воду</text>
  <g id="hornBtn" style="cursor:pointer" onclick="cmd('beep')">
    <rect x="4" y="40" width="52" height="42" fill="transparent"/>
    <path d="M10 52 L14 52 L14 60 L10 60 Z" fill="#3a4a5a" stroke="#8fa3c8" stroke-width="1"/>
    <path id="hornBody" d="M14 50 L32 42 L32 70 L14 62 Z"
          fill="#3a4a5a" stroke="#8fa3c8" stroke-width="1.5"/>
    <path id="hornWaves" d="M36 49 a9 9 0 0 1 0 14 M40 45 a14 14 0 0 1 0 22"
          fill="none" stroke="#3a4a5a" stroke-width="1.5" stroke-linecap="round"/>
  </g>
  <g id="stabBox" style="display:none">
    <text x="133" y="127" fill="#ffd24d" font-size="12"
          text-anchor="end" id="svgStab">[--]</text>
  </g>
  <g id="workBox" style="display:none">
    <text x="133" y="127" fill="#ffffff" font-size="12"
          text-anchor="end" id="svgWork">[--]</text>
  </g>
  <text x="150" y="18" fill="#ff4136" font-size="13" text-anchor="middle" id="svgTsa">--</text>
  <text x="133" y="140" fill="#ff9f43" font-size="12" text-anchor="end" id="svgTsar">--</text>
  <g font-size="11" font-weight="bold" text-anchor="middle">
    <rect id="pHbg" x="8" y="180" width="80" height="17" rx="8.5" fill="#2a3650"/>
    <text id="pHeat" x="48" y="192" fill="#8fa3c8">ТЭН</text>
    <rect id="pRbg" x="8" y="201" width="80" height="17" rx="8.5" fill="#2a3650"/>
    <text id="pRazg" x="48" y="213" fill="#8fa3c8">Разогрев</text>
    <rect id="pWbg" x="8" y="222" width="80" height="17" rx="8.5" fill="#2a3650"/>
    <text id="pWater" x="48" y="234" fill="#8fa3c8">Вода</text>
    <rect id="pVbg" x="8" y="243" width="80" height="17" rx="8.5" fill="#2a3650"/>
    <text id="pValve" x="48" y="255" fill="#8fa3c8">Клапан</text>
  </g>
</svg>
<div class="temps">
  <div class="temp" id="tCubeBox" style="--tc:#2ecc71"><div class="tl">Куб</div><div class="tv" id="tCubeVal">--</div><div class="tu">°C</div></div>
  <div class="temp" id="tTsarBox" style="--tc:#ff9f43"><div class="tl">Царга</div><div class="tv" id="tTsarVal">--</div><div class="tu">°C</div></div>
  <div class="temp" id="tTsaBox" style="--tc:#ff4136"><div class="tl">ТСА</div><div class="tv" id="tTsaVal">--</div><div class="tu">°C</div></div>
</div>
<div class="chips">
  <div class="chip" id="cHeat" style="--cc:#ff6b3d"><i></i>ТЭН</div>
  <div class="chip" id="cRazg" style="--cc:#ffb020"><i></i>Разогрев</div>
  <div class="chip" id="cWater" style="--cc:#35c4e8"><i></i>Вода</div>
  <div class="chip" id="cValve" style="--cc:#2ecc71"><i></i>Клапан</div>
</div>
</div>

<div class="card" id="cardProcess">
<div class="proc-head">
  <div id="state" class="state">Ожидание</div>
  <span class="pill hidden" id="demoPill">ДЕМО</span>
</div>
<div class="barwrap"><div class="bar"><div id="barFill"></div></div><b id="barPct">0%</b></div>
<div class="meta3">
  <div><span>Процесс</span><b id="mProc">--:--</b></div>
  <div><span>Операция</span><b id="mOp">--:--</b></div>
  <div><span>Сработки</span><b id="mTrips">0 / 3</b></div>
</div>
<div class="btngrid">
  <button class="btn dis" id="bStop" onclick="cmd('stop')">Стоп</button>
  <button class="btn next" id="bNext" onclick="cmd('next')">Разогрев</button>
  <button class="btn dis" id="bReset" onclick="cmd('reset')">Сброс аварии</button>
</div>
<div class="info" id="info"></div>

<div class="rail">
  <div class="rail-cap">Параметры на ходу · применяются сразу</div>
  <div class="qgrid">
    <button class="qt" id="qWater" style="--qc:#35c4e8" onclick="cmd('valveW')">💧<span>Вода</span></button>
    <button class="qt" id="qValve" style="--qc:#2ecc71" onclick="cmd('valve')">🔧<span>Клапан</span></button>
    <button class="qt" id="qMute" style="--qc:#e8a33d" onclick="toggleMute()">🔊<span>Звук</span></button>
    <button class="qt" id="qFs" style="--qc:#a855f7" onclick="fsToggle()">⛶<span>Экран</span></button>
  </div>
  <div class="segs" id="segFlow">
    <button type="button" data-v="0">Отбор по крану</button>
    <button type="button" data-v="1">По клапану</button>
  </div>
  <div class="steps">
    <div class="step"><span>Порог сработки, °C</span>
      <div><button onclick="bump('bodyCutTemp',-0.1)">−</button><b id="vCut">79.0</b><button onclick="bump('bodyCutTemp',0.1)">+</button></div>
    </div>
    <div class="step"><span>Гистерезис, °C</span>
      <div><button onclick="bump('hyst',-0.1)">−</button><b id="vHys">0.4</b><button onclick="bump('hyst',0.1)">+</button></div>
    </div>
    <div class="step"><span>Сработок до конца</span>
      <div><button onclick="bump('maxTrips',-1)">−</button><b id="vTrips">3</b><button onclick="bump('maxTrips',1)">+</button></div>
    </div>
  </div>
  <div class="sliders">
    <div class="sl"><div class="sl-top"><span>Конец разогрева</span><b id="lHeat">78.5°</b></div>
      <input type="range" id="sHeat" min="60" max="95" step="0.1"></div>
    <div class="sl"><div class="sl-top"><span>Порог воды</span><b id="lWater">70.0°</b></div>
      <input type="range" id="sWater" min="40" max="90" step="0.1"></div>
    <div class="sl"><div class="sl-top"><span>Работа на себя, мин</span><b id="lStab">30</b></div>
      <input type="range" id="sStab" min="1" max="120" step="1"></div>
  </div>
  <div class="rail-act">
    <button type="button" class="tbtn" onclick="paramsReset()">Сброс</button>
    <button type="button" class="tbtn" onclick="paramsRandom()">Случайно</button>
    <button type="button" class="tbtn" onclick="exportState()">Экспорт</button>
  </div>
  <div class="note">Клапан в режиме «Кран» включается только во время отбора тела —
  до этого плитка приглушена, а соленоид обесточен. Головы при этом всё равно
  показываются струёй: продукт идёт через открытый кран.</div>
</div>
</div>
</div>
)rawliteral";

// ================= НАСТРОЙКИ И СХЕМА (P2) =================
const char P2[] PROGMEM = R"rawliteral(
<div id="pgSet" class="wrap hidden">
<form onsubmit="return false">

<div class="card setbar">
  <span class="cnt" id="accCnt">Разделы настроек</span>
  <button type="button" class="tbtn" onclick="accAll(true)">Развернуть все</button>
  <button type="button" class="tbtn" onclick="accAll(false)">Свернуть все</button>
</div>

<div class="card set" style="--sc:#35c4e8" data-acc="sensors">
<button type="button" class="set-head" onclick="accToggle('sensors')">
  <span class="set-ico">🌡</span><span class="set-ttl">Датчики DS18B20</span>
  <span class="set-sum" id="sum_sensors">—</span><span class="set-chev">▾</span></button>
<div class="set-body" id="body_sensors"><div class="set-in">
<label>Куб</label><select id="f_cubeAddr"><option value="auto">Авто (по порядку на шине)</option></select>
<label>Царга</label><select id="f_tsargaAddr"><option value="auto">Авто (по порядку на шине)</option></select>
<label>ТСА (узел отбора)</label><select id="f_tsaAddr"><option value="auto">Авто (по порядку на шине)</option></select>
<div class="note">Найденные на шине датчики подставятся в списки автоматически
(список обновится после перезагрузки страницы). Как определить, какой где:
нагрейте нужное место пальцами — температура соответствующего датчика изменится.</div>
<label class="chk"><input type="checkbox" id="f_lostEmerg"> Вызов аварии при потере датчиков</label>
<div class="note">Включено: потеря датчика куба или ТСА дольше 30 секунд —
аварийный стоп (ТЭН гаснет, вода включается на 30 с). Потеря царги аварию
не вызывает — клапан отбора защищается закрытием.</div>
</div></div></div>

<div class="card set" style="--sc:#6c8cff" data-acc="net">
<button type="button" class="set-head" onclick="accToggle('net')">
  <span class="set-ico">🌐</span><span class="set-ttl">Сеть</span>
  <span class="set-sum" id="sum_net">—</span><span class="set-chev">▾</span></button>
<div class="set-body" id="body_net"><div class="set-in">
<label class="chk"><input type="checkbox" id="f_staticIp"> Постоянный IP (статический)</label>
<label>IP адрес контроллера</label><input type="text" id="f_ip" placeholder="192.168.1.50">
<label>Шлюз (адрес роутера)</label><input type="text" id="f_gw" placeholder="192.168.1.1">
<label>Маска подсети</label><input type="text" id="f_mask" placeholder="255.255.255.0">
<div class="note">Включено: контроллер всегда занимает указанный адрес.
При включении галочки поля подставятся из текущего адреса. DNS равен шлюзу.
Адрес применится ПОСЛЕ перезагрузки. Если адрес не подойдёт к сети,
контроллер сам попробует DHCP, а затем поднимет точку доступа Sinigal.</div>
<div class="note">Текущий адрес: <b id="curIpTxt">—</b></div>
<button type="button" class="tbtn" onclick="cmd('reboot')">Перезагрузить контроллер</button>
<div class="note">Перезагрузка доступна только в «Ожидание» или «Авария».</div>
</div></div></div>

<div class="card set" style="--sc:#a855f7" data-acc="auto">
<button type="button" class="set-head" onclick="accToggle('auto')">
  <span class="set-ico">⚙️</span><span class="set-ttl">Автоматизация</span>
  <span class="set-sum" id="sum_auto">—</span><span class="set-chev">▾</span></button>
<div class="set-body" id="body_auto"><div class="set-in">
<label class="chk"><input type="checkbox" id="f_autoWater"> Автоматическое включение воды</label>
<div class="note">Выключено: при достижении порога замигает надпись «Включи воду»
и зазвучит непрерывный сигнал — откройте воду кликом по клапану на схеме.</div>
<label class="chk"><input type="checkbox" id="f_autoFlow"> Автоматический переход по процессу</label>
<div class="note">При ручном переходе в «Отбор Тела» температура сработки
фиксируется как текущая царга ПЛЮС гистерезис — чтобы клапан не сработал
сразу же. При автопереходе порог берётся из настроек.</div>
<label>Скорость отбора управляется по</label>
<select id="f_flowMode"><option value="0">Кран (клапан открывается вручную)</option>
<option value="1">Клапан (авто: открыт/закрыт по секундам)</option></select>
<div id="blkHeadSpeed" class="hidden">
<label>Головы — клапан открыт, секунд</label>
<input type="number" step="1" id="f_headOpen">
<label>Головы — клапан закрыт, секунд</label>
<input type="number" step="1" id="f_headClose">
</div>
<div id="blkBodySpeed" class="hidden">
<label>Тело — клапан открыт, секунд</label>
<input type="number" step="1" id="f_bodyOpen">
<label>Тело — клапан закрыт, секунд</label>
<input type="number" step="1" id="f_bodyClose">
</div>
<div class="note">«Кран» — соленоид работает ТОЛЬКО в отборе тела. На головах
струя и мерный стакан всё равно показываются: продукт идёт через открытый кран.</div>
<div class="note">Мерный стакан: головы наполняются в 20 раз медленнее базовой
скорости, тело — в 10 раз. Поверхность жидкости живая: волна по верхнему краю,
от струи расходятся кольца ряби. При смене этапа стакан обнуляется.</div>
</div></div></div>

<div class="card set" style="--sc:#ff6b3d" data-acc="heat">
<button type="button" class="set-head" onclick="accToggle('heat')">
  <span class="set-ico">🔥</span><span class="set-ttl">Разогрев</span>
  <span class="set-sum" id="sum_heat">—</span><span class="set-chev">▾</span></button>
<div class="set-body" id="body_heat"><div class="set-in">
<label>Конец разогрева — температура в кубе, °C</label>
<input type="number" step="0.1" id="f_cubeEndTemp">
<div class="note">При достижении этой температуры канал разогрева гаснет и
колонна переходит к работе на себя.</div>
</div></div></div>

<div class="card set" style="--sc:#06d6a0" data-acc="cool">
<button type="button" class="set-head" onclick="accToggle('cool')">
  <span class="set-ico">💧</span><span class="set-ttl">Охлаждение</span>
  <span class="set-sum" id="sum_cool">—</span><span class="set-chev">▾</span></button>
<div class="set-body" id="body_cool"><div class="set-in">
<label id="lblWaterTemp">Ручное включение воды — температура в кубе, °C</label>
<input type="number" step="0.1" id="f_waterOnTemp">
<div class="note">Порог должен быть ниже конца разогрева — вода пойдёт заранее,
чтобы к моменту кипения холодильник уже был холодным.</div>
</div></div></div>

<div class="card set" style="--sc:#e8a33d" data-acc="stab">
<button type="button" class="set-head" onclick="accToggle('stab')">
  <span class="set-ico">⏱</span><span class="set-ttl">Работа на себя</span>
  <span class="set-sum" id="sum_stab">—</span><span class="set-chev">▾</span></button>
<div class="set-body" id="body_stab"><div class="set-in">
<label>Допуск стабильности температуры царги, ±°C</label>
<input type="number" step="0.1" id="f_stabTol">
<label>Окно стабильности: температура не меняется, минут</label>
<input type="number" step="1" id="f_stabHoldMin">
<label>Время работы на себя (отсчёт), минут</label>
<input type="number" step="1" id="f_stabMin">
<div class="note">Окно стартует только после прекращения дрейфа температуры.
Допуск «±0.2°» — полный разброс не более 0.4° внутри окна. Отсчёт срывается
назад к подбору, только если температура вне допуска 30 секунд подряд.</div>
</div></div></div>

<div class="card set" style="--sc:#2ecc71" data-acc="body">
<button type="button" class="set-head" onclick="accToggle('body')">
  <span class="set-ico">🎯</span><span class="set-ttl">Отбор тела</span>
  <span class="set-sum" id="sum_body">—</span><span class="set-chev">▾</span></button>
<div class="set-body" id="body_body"><div class="set-in">
<label>Температура сработки клапана, °C</label>
<input type="number" step="0.1" id="f_bodyCutTemp">
<label>Гистерезис клапана отбора, °C</label>
<input type="number" step="0.1" id="f_hyst">
<label>Число сработок клапана до конца отбора</label>
<input type="number" step="1" id="f_maxTrips">
<div class="note">Срабатывание засчитывается, только когда открытый клапан
закрывается ПО ДОСТИЖЕНИЮ температуры сработки.</div>
</div></div></div>

<div class="card set" style="--sc:#ff5fa2" data-acc="sound">
<button type="button" class="set-head" onclick="accToggle('sound')">
  <span class="set-ico">🔊</span><span class="set-ttl">Вывод звука</span>
  <span class="set-sum" id="sum_sound">—</span><span class="set-chev">▾</span></button>
<div class="set-body" id="body_sound"><div class="set-in">
<label class="chk"><input type="checkbox" id="f_sndBuzzer"> Пищалка (активный бузер на D7)</label>
<label class="chk"><input type="checkbox" id="f_sndWeb"> Веб-интерфейс (звук в браузере)</label>
<label>Тональность звука в браузере, Гц (300–5400)</label>
<input type="number" min="300" max="5400" step="20" id="f_buzzTone">
<div class="note">Активный бузер звучит на своей встроенной частоте —
тональность влияет только на звук в браузере. Кнопка 🔊 в верхней панели
приложения и плитка «Звук» глушат весь звук страницы одним нажатием.</div>
</div></div></div>

<div class="card set" style="--sc:#f43f5e" data-acc="sig">
<button type="button" class="set-head" onclick="accToggle('sig')">
  <span class="set-ico">🎵</span><span class="set-ttl">Звуковые уведомления</span>
  <span class="set-sum" id="sum_sig">—</span><span class="set-chev">▾</span></button>
<div class="set-body" id="body_sig"><div class="set-in">
<div id="sigRows"></div>
<div class="note">«Вкл» — сигнал активен, число — сколько гудков (1–10),
«длинный» — гудок по секунде, «короткий» — около трети секунды.</div>
</div></div></div>

<div class="card set" style="--sc:#b87333" data-acc="fin">
<button type="button" class="set-head" onclick="accToggle('fin')">
  <span class="set-ico">🏁</span><span class="set-ttl">Завершение процесса</span>
  <span class="set-sum" id="sum_fin">—</span><span class="set-chev">▾</span></button>
<div class="set-body" id="body_fin"><div class="set-in">
<label>Отключение ТЭНа после конца отбора, минут</label>
<input type="number" step="1" id="f_heatOffMin">
<label>Задержка отключения воды после ТЭНа, секунд (0–600)</label>
<input type="number" step="1" id="f_waterOffDelay">
<div class="note">После конца отбора клапан закрывается, через указанные
минуты гаснет ТЭН, а вода отключается ещё позже.</div>
</div></div></div>

<div class="card set" style="--sc:#ffd24d" data-acc="relay">
<button type="button" class="set-head" onclick="accToggle('relay')">
  <span class="set-ico">🔌</span><span class="set-ttl">Реле</span>
  <span class="set-sum" id="sum_relay">—</span><span class="set-chev">▾</span></button>
<div class="set-body" id="body_relay"><div class="set-in">
<label>Канал ТЭН (D1)</label>
<select id="f_rHeat"><option value="0">Прямой (НР): низкий уровень = включено</option>
<option value="1">Инверсный (НЗ): высокий уровень = включено</option></select>
<label>Канал Разогрева (D2)</label>
<select id="f_rRazg"><option value="0">Прямой (НР): низкий уровень = включено</option>
<option value="1">Инверсный (НЗ): высокий уровень = включено</option></select>
<label>Канал Клапана отбора (D5)</label>
<select id="f_rValve"><option value="0">Прямой (НР): низкий уровень = включено</option>
<option value="1">Инверсный (НЗ): высокий уровень = включено</option></select>
<label>Канал Клапана воды (D6)</label>
<select id="f_rWater"><option value="0">Прямой (НР): низкий уровень = включено</option>
<option value="1">Инверсный (НЗ): высокий уровень = включено</option></select>
<div class="note">Меняйте логику, только если точно знаете тип вашего реле-модуля.</div>
</div></div></div>

<div class="card set" style="--sc:#5eead4" data-acc="demo">
<button type="button" class="set-head" onclick="accToggle('demo')">
  <span class="set-ico">🧪</span><span class="set-ttl">Демо</span>
  <span class="set-sum" id="sum_demo">—</span><span class="set-chev">▾</span></button>
<div class="set-body" id="body_demo"><div class="set-in">
<label class="chk"><input type="checkbox" id="f_demo"> Демонстрационный режим</label>
<div class="note">Колонна «работает» на имитированных температурах.
ТЭН и разогрев на схеме горят, но реле физически не включаются.</div>
</div></div></div>

<div class="card set" style="--sc:#ff4136" data-acc="safe">
<button type="button" class="set-head" onclick="accToggle('safe')">
  <span class="set-ico">🛡</span><span class="set-ttl">Безопасность (ТСА)</span>
  <span class="set-sum" id="sum_safe">—</span><span class="set-chev">▾</span></button>
<div class="set-body" id="body_safe"><div class="set-in">
<label>Аварийная температура ТСА, °C</label>
<input type="number" step="0.1" id="f_tsaEmerg">
<label>Предупредительная температура ТСА, °C</label>
<input type="number" step="0.1" id="f_tsaWarn">
<div class="note">При предупредительной температуре один раз звучит сигнал.
Аварийный стоп — при аварийной температуре. В демо не звучит.</div>
</div></div></div>

<button class="save" onclick="saveForm()">Сохранить настройки</button>
<div id="saveMsg"></div>
</form>
</div>

<div id="pgSch" class="wrap hidden">
<div class="card" id="cardApp"><h3>Приложение и экран</h3>
<a class="dl" href="https://github.com/vova040788-code/Rekt/releases/latest/download/Sinigal.apk">Скачать приложение</a>
<div class="note">Android: откройте загруженный Sinigal.apk и нажмите «Установить».
В приложении звук и полный экран переключаются кнопками верхней панели —
рядом с обновлением страницы и солнышком (солнышко держит экран включённым).
В браузере те же действия доступны плитками «Звук» и «Экран»; на планшете
дополнительно отключите в меню Chrome «Версия для ПК».</div>
<div class="approw">
  <button type="button" class="tbtn" onclick="fsToggle()">Полный экран сейчас</button>
  <button type="button" class="tbtn" onclick="installPwa()">Установить как приложение</button>
</div>
<div class="note" id="pwaNote">Установка из браузера доступна, когда страница открыта
по адресу с защищённым соединением либо добавлена на домашний экран вручную.</div>

<h3 style="margin-top:16px">Оформление</h3>
<div class="note" style="margin-top:6px">Палитра меняет фон, карточки, кнопки и подсветку
целиком. Выбор сохраняется на этом устройстве и применяется мгновенно —
перезагрузка контроллера не нужна.</div>
<div class="themes" id="themeGrid"></div>
<div class="bgrow">
  <label for="bgPick">Свой цвет фона</label>
  <input type="color" id="bgPick" value="#0f1420">
  <button type="button" class="tbtn" onclick="bgReset()">Сбросить фон</button>
  <button type="button" class="tbtn" onclick="bgRandom()">Случайный</button>
</div>
<div class="note" id="bgNote">Свой цвет строит из выбранного оттенка всю тёмную
шкалу: фон, карточки, поля и границы. Акценты берутся из текущей палитры.</div>
</div>

<div class="card"><h3>Контакты (NodeMCU / Wemos D1 mini)</h3>
<table>
<tr><td class="pin">D1 (GPIO5)</td><td>Реле, канал 1 — ТЭН</td><td class="nt">логика настраивается</td></tr>
<tr><td class="pin">D2 (GPIO4)</td><td>Реле, канал 2 — Разогрев</td><td class="nt">логика настраивается</td></tr>
<tr><td class="pin">D5 (GPIO14)</td><td>Реле, канал 3 — Клапан отбора</td><td class="nt">логика настраивается</td></tr>
<tr><td class="pin">D6 (GPIO12)</td><td>Реле, канал 4 — Вода охлаждения</td><td class="nt">логика настраивается</td></tr>
<tr><td class="pin">D4 (GPIO2)</td><td>Шина 1-Wire, данные DS18B20</td><td class="nt">подтяжка 4.7 кОм на 3.3 В</td></tr>
<tr><td class="pin">D7 (GPIO13)</td><td>Активная пищалка (через NPN)</td><td class="nt">D7 → 1 кОм → база NPN</td></tr>
<tr><td class="pin">3V3</td><td>Питание датчиков</td><td class="nt warn">только 3.3 В!</td></tr>
<tr><td class="pin">VIN (5V)</td><td>Питание реле-модуля</td><td class="nt">если модуль 5-вольтовый</td></tr>
<tr><td class="pin">GND</td><td>Общий минус</td><td class="nt">один на всё</td></tr>
</table>
</div>
<div class="card"><h3>Датчики DS18B20</h3>
<ul>
<li>Все три датчика — <b>параллельно на одну шину</b>: данные на D4, красный на 3.3 В, чёрный на GND.</li>
<li>Одна подтяжка <b>4.7 кОм между D4 и 3.3 В</b> на всю шину.</li>
<li>Питание строго 3.3 В. От 5 В контроллер может выйти из строя.</li>
<li>Длинные линии — экранированный кабель или витая пара, экран на GND.</li>
</ul>
</div>
<div class="card"><h3>Пищалка</h3>
<ul>
<li>Используется <b>активный</b> бузер — со встроенным генератором.</li>
<li>Подключение: D7 → резистор 1 кОм → база NPN (BC547 / 2N2222 / S8050).</li>
<li>Эмиттер на GND, коллектор на «минус» бузера, «плюс» бузера на 5 В.</li>
<li>Общий GND обязателен.</li>
</ul>
</div>
<div class="card"><h3>Релейный модуль</h3>
<ul>
<li>Модули с оптопарой активны <b>низким уровнем</b> — прошивка это учитывает.</li>
<li>Для ТЭН берите реле или контактор <b>с запасом по току</b>, силовую коммутацию 220 В — в отдельном корпусе.</li>
</ul>
</div>
<div class="card"><h3>Питание и первый запуск</h3>
<ul>
<li>Wi-Fi работает только в сети <b>2.4 ГГц</b>.</li>
<li>При неудачном подключении поднимется точка доступа <b>Sinigal</b> (пароль sinigal1234), страница 192.168.4.1.</li>
<li>Первый запуск: при пустом кубе проверьте каждое реле кликом по клапанам на схеме.</li>
</ul>
</div>
<div class="card"><h3>Обновление прошивки (OTA)</h3>
<ul>
<li><b>Из Arduino IDE</b>: «Инструменты → Порт» → сетевой порт <b>sinigal.local</b>.</li>
<li>Во время идущего процесса обновление <b>отклоняется</b> — сначала «Стоп».</li>
<li>Размер флеша — вариант с пометкой OTA.</li>
</ul>
</div>
</div>
<div id="fwVer" class="fwver"></div>

<div class="scrim hidden" id="expScrim" onclick="expClose()"></div>
<div class="sheet hidden" id="expSheet">
<h3>Экспорт состояния</h3>
<div class="note" style="margin-top:0">Снимок настроек и текущих показаний. Скопируйте
текст или сохраните файлом — пригодится, чтобы сравнить прогоны.</div>
<textarea id="expText" readonly spellcheck="false"></textarea>
<div class="approw">
  <button type="button" class="tbtn" onclick="expCopy()">Скопировать</button>
  <button type="button" class="tbtn" onclick="expDownload()">Скачать JSON</button>
  <button type="button" class="tbtn" onclick="expClose()">Закрыть</button>
</div>
<div class="note" id="expNote"></div>
</div>
)rawliteral";

// ================= СКРИПТ СТРАНИЦЫ (P3) =================
const char P3[] PROGMEM = R"rawliteral(
<script>
'use strict';
window.onerror=function(m,s,l){var b=document.getElementById('errBox');
 if(b){b.style.display='block';b.textContent='Ошибка JS (строка '+l+'): '+m;}};
const NSIG=10;
const SIG_NAMES=['Сигнал начала','Сигнал отключения разогрева',
'Сигнал стабилизации температуры','Сигнал окончания работы на себя',
'Сигнал отбора голов','Сигнал отбора тела','Сигнал окончания работы',
'Сигнал предупреждения по ТСА','Сигнал потери датчика температуры',
'Сигнал температуры в кубе'];
const $=id=>document.getElementById(id);
function fT(s){let t=Math.floor(s),h=Math.floor(t/3600),m=Math.floor((t%3600)/60),x=t%60;
 return (h?h+':':'')+String(m).padStart(2,'0')+':'+String(x).padStart(2,'0');}
const UA=navigator.userAgent||'';
const IS_IOS=/iPad|iPhone|iPod/.test(UA)||(navigator.platform==='MacIntel'&&navigator.maxTouchPoints>1);
function isStandalone(){
 return (window.matchMedia&&window.matchMedia('(display-mode: standalone)').matches)
  ||(window.matchMedia&&window.matchMedia('(display-mode: fullscreen)').matches)
  ||navigator.standalone===true;
}
/* ================= ПАЛИТРЫ ================= */
const THEMES=[
{id:'copper',name:'Медь',sw:['#0f1420','#b87333','#ffd24d'],v:{
 bg:'#0f1420',glowA:'rgba(184,115,51,.14)',glowB:'rgba(53,196,232,.10)',barBg:'rgba(15,20,32,.93)',
 surface:'#1b2334',surface2:'#1e2739',field:'#141b2b',line:'#2a3650',line2:'#374563',
 text:'#e8ecf4',text2:'#8fa3c8',text3:'#5e6c87',text4:'#46536b',
 acc:'#b87333',acc2:'#e8a33d',acc3:'#ffd24d',onAcc:'#0f1420',
 ok:'#2ecc71',warn:'#ffb020',danger:'#ff4136',info:'#35c4e8',okText:'#9fd8b4',chipOff:'#2a3650'}},
{id:'graphite',name:'Графит',sw:['#14161a','#8a94a3','#ffcf5c'],v:{
 bg:'#14161a',glowA:'rgba(232,163,61,.10)',glowB:'rgba(140,160,190,.08)',barBg:'rgba(20,22,26,.93)',
 surface:'#1e2126',surface2:'#23272e',field:'#171a1f',line:'#31363f',line2:'#3d444f',
 text:'#eceff4',text2:'#a3adbb',text3:'#6f7a89',text4:'#545e6b',
 acc:'#8a94a3',acc2:'#d9a441',acc3:'#ffcf5c',onAcc:'#14161a',
 ok:'#2ecc71',warn:'#ffb020',danger:'#ff4136',info:'#6fb6d8',okText:'#a8d8bd',chipOff:'#31363f'}},
{id:'emerald',name:'Изумруд',sw:['#08170f','#1f9d5c','#7ef0ae'],v:{
 bg:'#08170f',glowA:'rgba(46,204,113,.16)',glowB:'rgba(6,214,160,.10)',barBg:'rgba(8,23,15,.93)',
 surface:'#10241a',surface2:'#142b20',field:'#0c1c14',line:'#1e3a2b',line2:'#27503a',
 text:'#e6f5ec',text2:'#8fc0a6',text3:'#5f8a72',text4:'#48685a',
 acc:'#1f9d5c',acc2:'#2ecc71',acc3:'#7ef0ae',onAcc:'#08170f',
 ok:'#2ecc71',warn:'#ffb020',danger:'#ff5a4e',info:'#35c4e8',okText:'#9fe0bb',chipOff:'#1e3a2b'}},
{id:'ocean',name:'Океан',sw:['#071522','#1f7fa8','#7fe3ff'],v:{
 bg:'#071522',glowA:'rgba(53,196,232,.16)',glowB:'rgba(90,169,230,.10)',barBg:'rgba(7,21,34,.93)',
 surface:'#0f2434',surface2:'#132c3f',field:'#0b1d2b',line:'#1c3550',line2:'#24466a',
 text:'#e6f2fa',text2:'#8fb4cc',text3:'#5d829b',text4:'#476476',
 acc:'#1f7fa8',acc2:'#35c4e8',acc3:'#7fe3ff',onAcc:'#071522',
 ok:'#2ecc71',warn:'#ffb020',danger:'#ff5a4e',info:'#35c4e8',okText:'#a5dcc0',chipOff:'#1c3550'}},
{id:'amethyst',name:'Аметист',sw:['#150c22','#7c3aed','#d8b4fe'],v:{
 bg:'#150c22',glowA:'rgba(168,85,247,.20)',glowB:'rgba(255,95,162,.10)',barBg:'rgba(21,12,34,.93)',
 surface:'#221634',surface2:'#2a1c3f',field:'#1a1029',line:'#38265a',line2:'#473272',
 text:'#f0e8fa',text2:'#b39fcc',text3:'#7f6a9b',text4:'#61507a',
 acc:'#7c3aed',acc2:'#a855f7',acc3:'#d8b4fe',onAcc:'#ffffff',
 ok:'#3ddc84',warn:'#ffb020',danger:'#ff5a6e',info:'#67d5f0',okText:'#b6e8cc',chipOff:'#38265a'}},
{id:'bordeaux',name:'Бордо',sw:['#1a0d12','#9f1239','#fda4af'],v:{
 bg:'#1a0d12',glowA:'rgba(244,63,94,.16)',glowB:'rgba(232,163,61,.10)',barBg:'rgba(26,13,18,.93)',
 surface:'#2a151c',surface2:'#331a22',field:'#201016',line:'#45222c',line2:'#5a2d3a',
 text:'#fae8ec',text2:'#cc9fa9',text3:'#96696f',text4:'#755057',
 acc:'#9f1239',acc2:'#f43f5e',acc3:'#fda4af',onAcc:'#ffffff',
 ok:'#3ddc84',warn:'#ffb020',danger:'#ff4136',info:'#5fc9e8',okText:'#c6e8cf',chipOff:'#45222c'}},
{id:'midnight',name:'Полночь',sw:['#05070c','#3b5bdb','#a5b8ff'],v:{
 bg:'#05070c',glowA:'rgba(108,140,255,.14)',glowB:'rgba(53,196,232,.07)',barBg:'rgba(5,7,12,.94)',
 surface:'#0d1119',surface2:'#11161f',field:'#090d14',line:'#1c2432',line2:'#263143',
 text:'#e9eef7',text2:'#93a1b8',text3:'#61708a',text4:'#4a566c',
 acc:'#3b5bdb',acc2:'#6c8cff',acc3:'#a5b8ff',onAcc:'#ffffff',
 ok:'#2ecc71',warn:'#ffb020',danger:'#ff4136',info:'#35c4e8',okText:'#9fd8b4',chipOff:'#1c2432'}},
{id:'paper',name:'Светлая',light:true,sw:['#f2ece2','#b87333','#9a5b12'],v:{
 bg:'#f2ece2',glowA:'rgba(184,115,51,.18)',glowB:'rgba(53,196,232,.14)',barBg:'rgba(242,236,226,.94)',
 surface:'#fffaf2',surface2:'#f7efe3',field:'#fffdf8',line:'#e0d3c0',line2:'#cdbca4',
 text:'#23201c',text2:'#6b6155',text3:'#8c8175',text4:'#a99e90',
 acc:'#b87333',acc2:'#d98e2a',acc3:'#9a5b12',onAcc:'#ffffff',
 ok:'#128a4b',warn:'#b26a00',danger:'#c0261c',info:'#1f7fa8',okText:'#2c6b4a',chipOff:'#e6dbca'}}
];
let LIGHT=false,PAL={chipOff:'#2a3650',text3:'#5e6c87'},themeId='copper',customBg='';
function setVars(v){const r=document.documentElement;for(const k in v)r.style.setProperty('--'+k,v[k]);}
function hexHsl(hex){
 const m=/^#?([a-f\d]{2})([a-f\d]{2})([a-f\d]{2})$/i.exec(hex);if(!m)return{h:220,s:25};
 const r=parseInt(m[1],16)/255,g=parseInt(m[2],16)/255,b=parseInt(m[3],16)/255;
 const mx=Math.max(r,g,b),mn=Math.min(r,g,b);let h=0,s=0;const l=(mx+mn)/2;
 const d=mx-mn;
 if(d){s=l>.5?d/(2-mx-mn):d/(mx+mn);
  h=mx===r?((g-b)/d+(g<b?6:0)):mx===g?((b-r)/d+2):((r-g)/d+4);h*=60;}
 return{h:Math.round(h),s:Math.round(s*100)};
}
function paintCustom(){
 if(!customBg)return;
 const c=hexHsl(customBg),h=c.h,s=Math.max(12,Math.min(60,c.s));
 const mk=(l,ss)=>'hsl('+h+' '+Math.round(ss)+'% '+Math.round(l)+'%)';
 const chip=mk(24,s*.45);
 setVars({bg:mk(7,s*.55),surface:mk(13,s*.5),surface2:mk(16,s*.5),field:mk(10,s*.55),
  line:chip,line2:mk(32,s*.45),barBg:'hsla('+h+','+Math.round(s*.55)+'%,7%,.93)',
  glowA:'hsla('+h+',75%,55%,.16)'});
 PAL.chipOff=chip;
 const mt=$('metaTheme');if(mt)mt.setAttribute('content',mk(7,s*.55));
}
function applyTheme(id,keepBg){
 const t=THEMES.find(x=>x.id===id)||THEMES[0];
 themeId=t.id;setVars(t.v);LIGHT=!!t.light;
 document.body.classList.toggle('light',LIGHT);
 PAL={chipOff:t.v.chipOff,text3:t.v.text3};
 const mt=$('metaTheme');if(mt)mt.setAttribute('content',t.v.bg);
 try{localStorage.setItem('sin_theme',t.id);}catch(e){}
 if(!keepBg)customBg='';
 if(customBg)paintCustom();
 markThemes();refreshAcc();
}
function markThemes(){
 const g=$('themeGrid');if(!g)return;
 [].forEach.call(g.children,b=>b.classList.toggle('on',b.dataset.id===themeId&&!customBg));
 const p=$('bgPick');if(p&&customBg)p.value=customBg;
 const n=$('bgNote');
 if(n)n.textContent=customBg
  ?'Свой цвет фона активен: '+customBg+'. Акценты — из палитры «'+(THEMES.find(x=>x.id===themeId)||THEMES[0]).name+'».'
  :'Свой цвет строит из выбранного оттенка всю тёмную шкалу: фон, карточки, поля и границы. Акценты берутся из текущей палитры.';
}
function buildThemes(){
 const g=$('themeGrid');if(!g)return;
 g.innerHTML=THEMES.map(t=>'<button type="button" class="th" data-id="'+t.id+'">'+
  '<i style="background:linear-gradient(135deg,'+t.sw[0]+' 0 42%,'+t.sw[1]+' 42% 74%,'+t.sw[2]+' 74% 100%)"></i>'+
  t.name+'</button>').join('');
 [].forEach.call(g.children,b=>b.addEventListener('click',()=>{
  customBg='';try{localStorage.removeItem('sin_bg');}catch(e){}
  applyTheme(b.dataset.id);ensureAudio();tone(70,1500);
 }));
}
function bgSet(hex){
 if(LIGHT)applyTheme('copper',true);
 customBg=hex;try{localStorage.setItem('sin_bg',hex);}catch(e){}
 paintCustom();markThemes();
}
function bgReset(){customBg='';try{localStorage.removeItem('sin_bg');}catch(e){}
 applyTheme(themeId);ensureAudio();tone(70,900);}
function bgRandom(){
 const h=Math.floor(Math.random()*360),s=28+Math.floor(Math.random()*26);
 const l=6+Math.floor(Math.random()*4);
 const hsl2hex=(H,S,L)=>{S/=100;L/=100;const k=n=>(n+H/30)%12;
  const a=S*Math.min(L,1-L);const f=n=>L-a*Math.max(-1,Math.min(k(n)-3,Math.min(9-k(n),1)));
  const to=v=>('0'+Math.round(v*255).toString(16)).slice(-2);
  return '#'+to(f(0))+to(f(8))+to(f(4));};
 bgSet(hsl2hex(h,s,l));ensureAudio();tone(70,1700);
}
/* ================= АККОРДЕОН ================= */
const ACC_KEYS=['sensors','net','auto','heat','cool','stab','body','sound','sig','fin','relay','demo','safe'];
let accState={};
function accLoad(){
 try{const s=localStorage.getItem('sin_acc');if(s)accState=JSON.parse(s);}catch(e){}
 if(!accState||typeof accState!=='object')accState={};
 ACC_KEYS.forEach(k=>{if(typeof accState[k]!=='boolean')accState[k]=(k==='sensors');});
}
function accSave(){try{localStorage.setItem('sin_acc',JSON.stringify(accState));}catch(e){}}
function accPaint(k){
 const card=document.querySelector('.card.set[data-acc="'+k+'"]');
 const body=$('body_'+k);if(!card||!body)return;
 const open=!!accState[k];
 card.classList.toggle('open',open);
 body.style.maxHeight=open?(body.scrollHeight+'px'):'0px';
}
function refreshAcc(){ACC_KEYS.forEach(k=>{const b=$('body_'+k);
 if(b&&accState[k])b.style.maxHeight=b.scrollHeight+'px';});accCount();}
function accCount(){
 const n=ACC_KEYS.filter(k=>accState[k]).length;
 const e=$('accCnt');if(e)e.textContent='Разделы настроек · раскрыто '+n+' из '+ACC_KEYS.length;
}
function accToggle(k){accState[k]=!accState[k];accSave();accPaint(k);accCount();
 ensureAudio();tone(45,accState[k]?1500:1000);}
function accAll(v){ACC_KEYS.forEach(k=>{accState[k]=v;accPaint(k);});accSave();accCount();}
/* ================= ЗВУК ================= */
let AC=null,webMute=false;
try{const m=localStorage.getItem('sin_mute');if(m!==null)webMute=(m==='1');}catch(e){}
function ensureAudio(){if(!AC){try{AC=new(window.AudioContext||window.webkitAudioContext)();}catch(e){}}
 if(AC&&AC.state==='suspended')AC.resume();}
document.addEventListener('click',ensureAudio);
document.addEventListener('touchstart',ensureAudio);
function toneFreq(){return (cfg&&cfg.buzzTone)?cfg.buzzTone:2500;}
function tone(ms,fq){if(webMute||!AC)return;
 try{const o=AC.createOscillator(),g=AC.createGain();
 o.type='square';o.frequency.value=fq||toneFreq();
 g.gain.setValueAtTime(0.07,AC.currentTime);
 g.gain.exponentialRampToValueAtTime(0.001,AC.currentTime+ms/1000);
 o.connect(g);g.connect(AC.destination);o.start();o.stop(AC.currentTime+ms/1000);}catch(e){}}
function beeps(n,on,off){const f=toneFreq();
 for(let i=0;i<n;i++)setTimeout(()=>tone(on,f),i*(on+off));}
function playTest(k){ensureAudio();
 if(cfg)beeps(cfg.sigCount[k],cfg.sigLong[k]?1000:300,cfg.sigLong[k]?400:200);}
function muteSync(){
 const q=$('qMute');
 if(q){q.firstChild.nodeValue=webMute?'🔇':'🔊';q.classList.toggle('on',!webMute);}
 try{if(window.SinigalApp&&window.SinigalApp.onMuteChanged)window.SinigalApp.onMuteChanged(webMute);}catch(e){}
}
function toggleMute(){webMute=!webMute;
 try{localStorage.setItem('sin_mute',webMute?'1':'0');}catch(e){}
 muteSync();if(!webMute){ensureAudio();tone(130);}return webMute;}
window.sinGetMute=function(){return webMute;};
window.sinSetMute=function(v){webMute=!!v;
 try{localStorage.setItem('sin_mute',webMute?'1':'0');}catch(e){}
 muteSync();return webMute;};
window.sinToggleMute=function(){return toggleMute();};
/* ================= ПОЛНЫЙ ЭКРАН ================= */
const rootEl=document.documentElement;
let appFs=false;
function hasBridge(){return !!(window.SinigalApp&&window.SinigalApp.toggleFullscreen);}
function fsEl(){return document.fullscreenElement||document.webkitFullscreenElement||null;}
function fsCan(){return !!(rootEl.requestFullscreen||rootEl.webkitRequestFullscreen);}
function fsSync(){
 const on=!!fsEl()||appFs,sa=isStandalone();
 const q=$('qFs');
 if(q){q.firstChild.nodeValue=on?'⤡':'⛶';q.classList.toggle('on',on||sa);}
}
window.sinFsSync=function(v){appFs=!!v;fsSync();};
async function fsToggle(){
 if(hasBridge()){try{window.SinigalApp.toggleFullscreen();}catch(e){}return;}
 if(fsEl()){
  try{if(document.exitFullscreen)await document.exitFullscreen();
      else if(document.webkitExitFullscreen)document.webkitExitFullscreen();}catch(e){}
  try{localStorage.setItem('sin_fs','0');}catch(e){}
  fsSync();return;
 }
 if(!fsCan()){
  setTab('main');
  $('iosHint').classList.remove('hidden');
  $('iosHint').scrollIntoView({behavior:'smooth',block:'center'});
  return;}
 try{
  if(rootEl.requestFullscreen)await rootEl.requestFullscreen({navigationUI:'hide'});
  else rootEl.webkitRequestFullscreen();
 }catch(e){}
 try{localStorage.setItem('sin_fs','1');}catch(e){}
 fsSync();
}
document.addEventListener('fullscreenchange',fsSync);
document.addEventListener('webkitfullscreenchange',fsSync);
let fsTried=false;
document.addEventListener('pointerdown',()=>{
 if(fsTried||hasBridge())return;
 let want=false;try{want=localStorage.getItem('sin_fs')==='1';}catch(e){}
 if(want&&fsCan()&&!fsEl()&&!isStandalone()){fsTried=true;fsToggle();}
});
let pwaPrompt=null;
window.addEventListener('beforeinstallprompt',e=>{e.preventDefault();pwaPrompt=e;
 $('pwaNote').textContent='Установка доступна: нажмите «Установить как приложение» — иконка появится на рабочем столе, запуск будет без панелей браузера.';});
window.addEventListener('appinstalled',()=>{pwaPrompt=null;
 $('pwaNote').textContent='Приложение установлено. Запускайте с иконки «Синигал».';fsSync();});
function installPwa(){
 if(pwaPrompt){pwaPrompt.prompt();
  pwaPrompt.userChoice.then(r=>{pwaPrompt=null;
   $('pwaNote').textContent=r.outcome==='accepted'?'Установка запущена.':'Установка отменена.';});
  return;}
 $('pwaNote').textContent=IS_IOS
  ?'Safari: Поделиться → На экран «Домой» → Добавить. Запуск с иконки открывает без панелей.'
  :'Меню браузера → «Установить приложение» / «Добавить на главный экран». На планшете отключите «Версия для ПК».';
}
/* ================= АНИМАЦИИ СХЕМЫ ================= */
function elNS(tag,attrs){const e=document.createElementNS('http://www.w3.org/2000/svg',tag);
 for(const k in attrs)e.setAttribute(k,attrs[k]);return e;}
function initAnims(){
 const col=$('bubbles');
 for(let i=0;i<16;i++){
  const c=elNS('circle',{r:(1+Math.random()*1.4).toFixed(1),
   cx:(144.5+Math.random()*13).toFixed(1),
   cy:(102+Math.random()*82).toFixed(1),fill:'#cfeeff','fill-opacity':'0.45'});
  c.style.setProperty('--d',(2+Math.random()*2.5).toFixed(2)+'s');
  c.style.setProperty('--dl',(Math.random()*3.5).toFixed(2)+'s');
  c.style.setProperty('--dx',((Math.random()*12-6).toFixed(1))+'px');
  col.appendChild(c);}
 const rn=$('rain');
 for(let i=0;i<14;i++){
  const e=elNS('ellipse',{cx:(144.5+Math.random()*11).toFixed(1),cy:(62+Math.random()*26).toFixed(1),
   rx:'0.7',ry:(1.4+Math.random()*1.6).toFixed(1),fill:'#9fd8ff','fill-opacity':'0.65'});
  e.style.setProperty('--d',(0.8+Math.random()*0.8).toFixed(2)+'s');
  e.style.setProperty('--dl',(Math.random()*1.5).toFixed(2)+'s');
  rn.appendChild(e);}
 const cb=$('cubeBubbles');
 for(let i=0;i<18;i++){
  const c=elNS('circle',{r:(0.8+Math.random()*1.6).toFixed(1),
   cx:(105+Math.random()*92).toFixed(1),cy:(230+Math.random()*36).toFixed(1),fill:'#8fd6ff'});
  c.style.setProperty('--d',(1.6+Math.random()*2.2).toFixed(2)+'s');
  c.style.setProperty('--dl',(Math.random()*3.5).toFixed(2)+'s');
  cb.appendChild(c);}
}
let cfg=null,st=null,prevSeq=-1,wwBeepAt=0,fwShown='',pourStage=-1;
let cupLevel=0,cupPour=false,cupHeads=false,cupWaveT=0,cupAmp=0,cupLast=0;
const CUP_X0=216,CUP_X1=246,CUP_BOT=272,CUP_SPAN=54,CUP_N=14;
const cupEl={};
function cupInit(){
 cupEl.liq=$('cupLiquid');cupEl.sheen=$('cupSheen');cupEl.surf=$('cupSurface');
 cupEl.r1=$('cupRipple1');cupEl.r2=$('cupRipple2');cupEl.page=$('pgMain');
 requestAnimationFrame(cupFrame);
}
function cupWave(top,amp,ph,k1,k2,k3,s1,s2,s3){
 let d='';
 for(let i=0;i<=CUP_N;i++){
  const u=i/CUP_N,x=CUP_X0+(CUP_X1-CUP_X0)*u;
  const y=top+amp*Math.sin(u*k1+ph*s1)
            +amp*0.42*Math.sin(u*k2-ph*s2)
            +amp*0.22*Math.sin(u*k3+ph*s3);
  d+=(i?'L':'M')+x.toFixed(2)+' '+y.toFixed(2);
 }
 return d;
}
function cupFrame(ts){
 requestAnimationFrame(cupFrame);
 if(!cupEl.liq)return;
 if(!cupLast)cupLast=ts;
 let dt=(ts-cupLast)/1000;cupLast=ts;
 if(dt>0.25)dt=0.25;if(dt<0)dt=0;
 cupWaveT+=dt;
 if(cupEl.page&&cupEl.page.classList.contains('hidden'))return;
 const target=cupPour?(cupHeads?1.05:1.65):0.30;
 cupAmp+=(target-cupAmp)*Math.min(1,dt*2.6);
 const lvl=Math.max(0,Math.min(1,cupLevel));
 if(lvl<=0.0025){
  cupEl.liq.setAttribute('d','');cupEl.sheen.setAttribute('d','');
  cupEl.surf.setAttribute('d','');
  cupEl.r1.setAttribute('stroke-opacity','0');
  cupEl.r2.setAttribute('stroke-opacity','0');
  return;
 }
 const top=CUP_BOT-lvl*CUP_SPAN,depth=lvl*CUP_SPAN;
 const amp=Math.min(cupAmp,Math.max(0.18,depth*0.30));
 const ph=cupWaveT*(cupPour?(cupHeads?2.0:2.9):0.95);
 const dTop=cupWave(top,amp,ph,6.6,11.3,3.1,2.0,3.1,1.3);
 cupEl.liq.setAttribute('d',dTop+'L'+CUP_X1+' '+CUP_BOT+'L'+CUP_X0+' '+CUP_BOT+'Z');
 const dSheen=cupWave(top+1.7,amp*0.75,ph,5.2,9.7,2.4,-1.7,2.4,1.1);
 cupEl.sheen.setAttribute('d',dSheen+'L'+CUP_X1+' '+CUP_BOT+'L'+CUP_X0+' '+CUP_BOT+'Z');
 cupEl.surf.setAttribute('d',dTop);
 if(cupPour){
  const rate=cupHeads?0.85:1.35;
  const k1=(cupWaveT*rate)%1,k2=(cupWaveT*rate+0.5)%1;
  const cy=(top+0.7).toFixed(2);
  cupEl.r1.setAttribute('cy',cy);
  cupEl.r1.setAttribute('rx',(1.2+k1*10.5).toFixed(2));
  cupEl.r1.setAttribute('ry',(0.45+k1*2.3).toFixed(2));
  cupEl.r1.setAttribute('stroke-opacity',(0.38*(1-k1)).toFixed(3));
  cupEl.r2.setAttribute('cy',cy);
  cupEl.r2.setAttribute('rx',(1.2+k2*10.5).toFixed(2));
  cupEl.r2.setAttribute('ry',(0.45+k2*2.3).toFixed(2));
  cupEl.r2.setAttribute('stroke-opacity',(0.26*(1-k2)).toFixed(3));
 }else{
  cupEl.r1.setAttribute('stroke-opacity','0');
  cupEl.r2.setAttribute('stroke-opacity','0');
 }
}
/* ================= ОБМЕН ================= */
async function api(u){try{const r=await fetch(u,{cache:'no-store'});return await r.json();}catch(e){return null;}}
function cmd(d){
 if(d==='valve'||d==='valveW'){ensureAudio();tone(90,d==='valveW'?1400:1900);}
 fetch('/api/cmd?d='+encodeURIComponent(d));
}
async function loadCfg(){const c=await api('/api/cfg');if(c){cfg=c;fillForm();syncQuick();}}
async function loadSensors(){
 const s=await api('/api/sensors');if(!s)return;
 ['f_cubeAddr','f_tsargaAddr','f_tsaAddr'].forEach(id=>{
  const sel=$(id);const cur=sel.value;
  while(sel.options.length>1)sel.remove(1);
  s.addrs.forEach((a,i)=>{const o=document.createElement('option');
   o.value=a;o.textContent='Датчик '+(i+1)+' — '+a;sel.appendChild(o);});
  if(cur)sel.value=cur;});
 refreshAcc();
}
let pendVals={},pendT=null;
function flushPend(){
 const keys=Object.keys(pendVals);if(!keys.length)return;
 const p=new URLSearchParams();keys.forEach(k=>p.set(k,pendVals[k]));pendVals={};
 fetch('/api/save?'+p.toString()).then(()=>loadCfg());
}
const BUMP={bodyCutTemp:{min:20,max:150,dec:1,f:'f_bodyCutTemp',hz:1600},
            hyst:{min:0.1,max:5,dec:1,f:'f_hyst',hz:1200},
            maxTrips:{min:1,max:20,dec:0,f:'f_maxTrips',hz:1000}};
function bump(key,delta){
 if(!cfg||!BUMP[key])return;
 const b=BUMP[key];
 let v=(+cfg[key]||0)+delta;
 v=Math.max(b.min,Math.min(b.max,v));
 cfg[key]=b.dec?Math.round(v*10)/10:Math.round(v);
 pendVals[key]=cfg[key];
 syncQuick();summaries();
 const f=$(b.f);if(f)f.value=cfg[key];
 ensureAudio();tone(60,b.hz);
 clearTimeout(pendT);pendT=setTimeout(flushPend,500);
}
function queue(key,val){
 pendVals[key]=val;
 clearTimeout(pendT);pendT=setTimeout(flushPend,450);
}
function syncQuick(){
 if(!cfg)return;
 $('vCut').textContent=(+cfg.bodyCutTemp).toFixed(1);
 $('vHys').textContent=(+cfg.hyst).toFixed(1);
 $('vTrips').textContent=cfg.maxTrips;
 const sh=$('sHeat'),sw=$('sWater'),ss=$('sStab');
 sh.value=cfg.cubeEndTemp;sw.value=cfg.waterOnTemp;ss.value=cfg.stabMin;
 $('lHeat').textContent=(+cfg.cubeEndTemp).toFixed(1)+'°';
 $('lWater').textContent=(+cfg.waterOnTemp).toFixed(1)+'°';
 $('lStab').textContent=cfg.stabMin;
 [sh,sw,ss].forEach(sl=>{
  const p=(sl.value-sl.min)/(sl.max-sl.min)*100;
  sl.style.setProperty('--fill',Math.max(0,Math.min(100,p))+'%');});
 [].forEach.call($('segFlow').children,b=>
  b.classList.toggle('on',(+b.dataset.v)===(cfg.flowMode?1:0)));
}
function slide(id,key,dec,fid){
 const el=$(id);
 el.addEventListener('input',()=>{
  if(!cfg)return;
  let v=+el.value;
  if(key==='waterOnTemp'&&cfg.cubeEndTemp&&v>=cfg.cubeEndTemp){
   v=Math.round((cfg.cubeEndTemp-0.5)*10)/10;el.value=v;}
  if(key==='cubeEndTemp'&&cfg.waterOnTemp&&v<=cfg.waterOnTemp){
   cfg.waterOnTemp=Math.round((v-1)*10)/10;queue('waterOnTemp',cfg.waterOnTemp);
   const fw=$('f_waterOnTemp');if(fw)fw.value=cfg.waterOnTemp;}
  cfg[key]=dec?Math.round(v*10)/10:Math.round(v);
  queue(key,cfg[key]);
  const f=$(fid);if(f)f.value=cfg[key];
  syncQuick();summaries();
 });
 el.addEventListener('change',()=>{ensureAudio();tone(50,1300);});
}
function pushParams(o){
 const p=new URLSearchParams();
 Object.keys(o).forEach(k=>{cfg[k]=o[k];p.set(k,o[k]);});
 syncQuick();summaries();
 ['f_cubeEndTemp','f_waterOnTemp','f_bodyCutTemp','f_hyst','f_maxTrips','f_stabMin'].forEach(id=>{
  const map={f_cubeEndTemp:'cubeEndTemp',f_waterOnTemp:'waterOnTemp',f_bodyCutTemp:'bodyCutTemp',
   f_hyst:'hyst',f_maxTrips:'maxTrips',f_stabMin:'stabMin'};
  const e=$(id);if(e)e.value=cfg[map[id]];});
 const fm=$('f_flowMode');if(fm)fm.value=cfg.flowMode?'1':'0';
 syncFlowMode();
 fetch('/api/save?'+p.toString()).then(()=>loadCfg());
}
function paramsReset(){
 pushParams({cubeEndTemp:78.5,waterOnTemp:70,bodyCutTemp:79,hyst:0.4,maxTrips:3,stabMin:30,flowMode:0});
 ensureAudio();tone(140,800);
 $('info').innerHTML='<div>Параметры сброшены к заводским и записаны в контроллер.</div>';
}
function paramsRandom(){
 const ce=Math.round((76+Math.random()*4)*10)/10;
 pushParams({cubeEndTemp:ce,
  waterOnTemp:Math.round((ce-6-Math.random()*4)*10)/10,
  bodyCutTemp:Math.round((78+Math.random()*2)*10)/10,
  hyst:Math.round((0.3+Math.random()*0.5)*10)/10,
  maxTrips:2+Math.floor(Math.random()*4),
  stabMin:15+Math.floor(Math.random()*30)});
 ensureAudio();tone(140,1900);
 $('info').innerHTML='<div>Подобран случайный набор параметров — проверьте пороги перед пуском.</div>';
}
/* ---------- экспорт ---------- */
function exportState(){
 const obj={
  device:'Sinigal',fw:fwShown||'—',
  time:new Date().toISOString(),
  state:st?{stage:st.stName,sc:st.sc,tCube:st.tCube,tTsarga:st.tTsarga,tTsa:st.tTsa,
   heat:!!st.heat,razg:!!st.razg,water:!!st.water,valve:!!st.valve,
   procSec:st.procSec,opSec:st.opSec,trips:st.trips,maxTrips:st.maxTrips,
   stabTemp:st.stabTemp,stabSpread:st.stabSpread,ip:st.curIp}:null,
  config:cfg||null
 };
 $('expText').value=JSON.stringify(obj,null,2);
 $('expNote').textContent='';
 $('expScrim').classList.remove('hidden');
 $('expSheet').classList.remove('hidden');
 ensureAudio();tone(90,1600);
}
function expClose(){
 $('expScrim').classList.add('hidden');
 $('expSheet').classList.add('hidden');
}
function expCopy(){
 const t=$('expText');t.focus();t.select();
 let ok=false;
 try{ok=document.execCommand('copy');}catch(e){}
 if(!ok&&navigator.clipboard){navigator.clipboard.writeText(t.value).then(()=>{
  $('expNote').textContent='Скопировано в буфер обмена.';},()=>{
  $('expNote').textContent='Выделите текст и скопируйте вручную.';});return;}
 $('expNote').textContent=ok?'Скопировано в буфер обмена.':'Выделите текст и скопируйте вручную.';
}
function expDownload(){
 try{
  const blob=new Blob([$('expText').value],{type:'application/json'});
  const url=URL.createObjectURL(blob);
  const a=document.createElement('a');
  a.href=url;a.download='sinigal-state.json';
  document.body.appendChild(a);a.click();a.remove();
  setTimeout(()=>URL.revokeObjectURL(url),4000);
  $('expNote').textContent='Файл sinigal-state.json отправлен на скачивание.';
 }catch(e){$('expNote').textContent='Скачивание недоступно — используйте «Скопировать».';}
}
/* ---------- форма настроек ---------- */
function sigRows(){let s='';for(let k=0;k<NSIG;k++){
 s+='<div class="sigrow"><div class="signame">'+SIG_NAMES[k]+'</div><div class="sigctl">'+
 '<label class="chk" style="margin:0;font-size:12px;color:var(--text2)">'+
 '<input type="checkbox" id="sg'+k+'on"'+(cfg.sigOn[k]?' checked':'')+'> вкл</label>'+
 '<input type="number" min="1" max="10" id="sg'+k+'cnt" value="'+cfg.sigCount[k]+'">'+
 '<select id="sg'+k+'len"><option value="1"'+(cfg.sigLong[k]?' selected':'')+'>длинный</option>'+
 '<option value="0"'+(cfg.sigLong[k]?'':' selected')+'>короткий</option></select>'+
 '<button type="button" class="tbtn" onclick="playTest('+k+')">Проверить</button>'+
 '</div></div>';}
 $('sigRows').innerHTML=s;}
function syncWaterField(){const aw=$('f_autoWater'),lbl=$('lblWaterTemp');
 if(!aw||!lbl)return;
 lbl.textContent=aw.checked?
  'Включение воды — температура в кубе, °C':
  'Ручное включение воды — температура в кубе, °C';}
function syncFlowMode(){const on=$('f_flowMode').value==='1';
 $('blkHeadSpeed').classList.toggle('hidden',!on);
 $('blkBodySpeed').classList.toggle('hidden',!on);refreshAcc();}
function summaries(){
 if(!cfg)return;
 const S=(k,t)=>{const e=$('sum_'+k);if(e)e.textContent=t;};
 const assigned=[cfg.cubeAddr,cfg.tsargaAddr,cfg.tsaAddr].filter(v=>v&&v!=='auto').length;
 S('sensors',(assigned?assigned+' привязано':'авто-порядок')+(cfg.lostEmerg?' · авария':''));
 S('net',cfg.staticIp?('IP '+cfg.ip):'DHCP');
 S('auto',(cfg.flowMode?'клапан':'кран')+' · '+(cfg.autoFlow?'авто':'ручной'));
 S('heat',(+cfg.cubeEndTemp).toFixed(1)+'°');
 S('cool',(+cfg.waterOnTemp).toFixed(1)+'°');
 S('stab','±'+(+cfg.stabTol).toFixed(1)+'° · '+cfg.stabHoldMin+'м · '+cfg.stabMin+'м');
 S('body',(+cfg.bodyCutTemp).toFixed(1)+'° · ×'+cfg.maxTrips);
 S('sound',(cfg.sndOnBuzzer?'бузер':'—')+' / '+(cfg.sndOnWeb?'браузер':'—'));
 let on=0;for(let k=0;k<NSIG;k++)if(cfg.sigOn[k])on++;
 S('sig',on+' из '+NSIG);
 S('fin',cfg.heatOffMin+'м + '+cfg.waterOffDelaySec+'с');
 S('relay','ТЭН '+(cfg.rHeat?'НЗ':'НР'));
 S('demo',cfg.demo?'включён':'выключен');
 S('safe',(+cfg.tsaEmerg).toFixed(0)+'° / '+(+cfg.tsaWarn).toFixed(0)+'°');
}
function fillForm(){if(!cfg)return;
 $('f_cubeEndTemp').value=cfg.cubeEndTemp;
 $('f_waterOnTemp').value=cfg.waterOnTemp;
 $('f_stabTol').value=cfg.stabTol;
 $('f_stabHoldMin').value=cfg.stabHoldMin;
 $('f_stabMin').value=cfg.stabMin;
 $('f_bodyCutTemp').value=cfg.bodyCutTemp;
 $('f_hyst').value=cfg.hyst;
 $('f_maxTrips').value=cfg.maxTrips;
 $('f_sndBuzzer').checked=cfg.sndOnBuzzer;
 $('f_sndWeb').checked=cfg.sndOnWeb;
 $('f_buzzTone').value=cfg.buzzTone;
 $('f_lostEmerg').checked=cfg.lostEmerg;
 $('f_autoWater').checked=cfg.autoWater;
 $('f_autoFlow').checked=cfg.autoFlow;
 $('f_flowMode').value=cfg.flowMode?'1':'0';
 $('f_headOpen').value=cfg.headOpenSec;
 $('f_headClose').value=cfg.headCloseSec;
 $('f_bodyOpen').value=cfg.bodyOpenSec;
 $('f_bodyClose').value=cfg.bodyCloseSec;
 $('f_heatOffMin').value=cfg.heatOffMin;
 $('f_waterOffDelay').value=cfg.waterOffDelaySec;
 $('f_tsaEmerg').value=cfg.tsaEmerg;
 $('f_tsaWarn').value=cfg.tsaWarn;
 $('f_rHeat').value=cfg.rHeat?'1':'0';
 $('f_rRazg').value=cfg.rRazg?'1':'0';
 $('f_rValve').value=cfg.rValve?'1':'0';
 $('f_rWater').value=cfg.rWater?'1':'0';
 $('f_demo').checked=!!cfg.demo;
 $('f_staticIp').checked=!!cfg.staticIp;
 $('f_ip').value=cfg.ip; $('f_gw').value=cfg.gw; $('f_mask').value=cfg.mask;
 ['f_cubeAddr','f_tsargaAddr','f_tsaAddr'].forEach((id,i)=>{
  const v=[cfg.cubeAddr,cfg.tsargaAddr,cfg.tsaAddr][i];const sel=$(id);
  if(v&&v!=='auto'){let opt=[].slice.call(sel.options).find(o=>o.value===v);
   if(!opt){const o=document.createElement('option');o.value=v;o.textContent=v;sel.appendChild(o);}
   sel.value=v;}else sel.value='auto';});
 sigRows();syncWaterField();syncFlowMode();summaries();refreshAcc();
 $('saveMsg').textContent='';}
async function saveForm(){
 if(!cfg)return;
 const p=new URLSearchParams();
 p.set('cubeEndTemp',$('f_cubeEndTemp').value);
 p.set('waterOnTemp',$('f_waterOnTemp').value);
 p.set('stabTol',$('f_stabTol').value);
 p.set('stabHoldMin',$('f_stabHoldMin').value);
 p.set('stabMin',$('f_stabMin').value);
 p.set('bodyCutTemp',$('f_bodyCutTemp').value);
 p.set('hyst',$('f_hyst').value);
 p.set('maxTrips',$('f_maxTrips').value);
 p.set('sndOnBuzzer',$('f_sndBuzzer').checked?'1':'0');
 p.set('sndOnWeb',$('f_sndWeb').checked?'1':'0');
 p.set('buzzTone',$('f_buzzTone').value);
 p.set('lostEmerg',$('f_lostEmerg').checked?'1':'0');
 p.set('autoWater',$('f_autoWater').checked?'1':'0');
 p.set('autoFlow',$('f_autoFlow').checked?'1':'0');
 p.set('flowMode',$('f_flowMode').value);
 p.set('headOpen',$('f_headOpen').value);
 p.set('headClose',$('f_headClose').value);
 p.set('bodyOpen',$('f_bodyOpen').value);
 p.set('bodyClose',$('f_bodyClose').value);
 p.set('heatOffMin',$('f_heatOffMin').value);
 p.set('waterOffDelay',$('f_waterOffDelay').value);
 p.set('tsaEmerg',$('f_tsaEmerg').value);
 p.set('tsaWarn',$('f_tsaWarn').value);
 p.set('rHeat',$('f_rHeat').value);
 p.set('rRazg',$('f_rRazg').value);
 p.set('rValve',$('f_rValve').value);
 p.set('rWater',$('f_rWater').value);
 p.set('demo',$('f_demo').checked?'1':'0');
 p.set('staticIp',$('f_staticIp').checked?'1':'0');
 p.set('ip',$('f_ip').value); p.set('gw',$('f_gw').value); p.set('mask',$('f_mask').value);
 for(let k=0;k<NSIG;k++){p.set('sigOn'+k,$('sg'+k+'on').checked?'1':'0');
  p.set('sigCount'+k,$('sg'+k+'cnt').value);
  p.set('sigLong'+k,$('sg'+k+'len').value);}
 p.set('cubeAddr',$('f_cubeAddr').value);
 p.set('tsargaAddr',$('f_tsargaAddr').value);
 p.set('tsaAddr',$('f_tsaAddr').value);
 await fetch('/api/save?'+p.toString());
 $('saveMsg').textContent='Сохранено — настройки применены';
 ensureAudio();tone(120,1800);
 loadCfg();
}
function setTab(t){['main','set','sch'].forEach(x=>{
 $('pg'+x.charAt(0).toUpperCase()+x.slice(1)).classList.toggle('hidden',x!==t);});
 $('tabMain').classList.toggle('act',t==='main');
 $('tabSet').classList.toggle('act',t==='set');
 $('tabSch').classList.toggle('act',t==='sch');
 window.scrollTo({top:0,behavior:'smooth'});
 setTimeout(refreshAcc,60);}
/* ================= ОТРИСОВКА ================= */
function setT(id,v,col){const e=$(id);if(!e)return;
 if(v===null||v===undefined){e.textContent='--';e.setAttribute('fill',PAL.text3);return;}
 e.textContent=v.toFixed(1)+'\u00B0C';e.setAttribute('fill',col);}
function badge(bg,tx,on,col){$(bg).setAttribute('fill',on?col:PAL.chipOff);
 $(tx).setAttribute('fill',on?'#0f1420':PAL.text3);}
function tile(valId,boxId,v){
 const e=$(valId),b=$(boxId);if(!e||!b)return;
 if(v===null||v===undefined){e.textContent='--';b.classList.add('lost');}
 else{e.textContent=v.toFixed(1);b.classList.remove('lost');}
}
function render(){if(!st)return;
 const ci=$('curIpTxt'); if(ci&&st.curIp)ci.textContent=st.curIp;
 const sc=st.sc;
 $('bubbles').classList.toggle('bubOn',!!st.heat);
 $('rain').classList.toggle('rainOn',!!st.water);
 $('cubeBubbles').classList.toggle('cubOn',!!(st.heat||st.razg));
 setT('svgCube',st.tCube,LIGHT?'#0f7a43':'#2ecc71');
 setT('svgTsar',st.tTsarga,LIGHT?'#a85a00':'#ff9f43');
 setT('svgTsa',st.tTsa,LIGHT?'#c0261c':'#ff4136');
 tile('tCubeVal','tCubeBox',st.tCube);
 tile('tTsarVal','tTsarBox',st.tTsarga);
 tile('tTsaVal','tTsaBox',st.tTsa);
 $('cHeat').classList.toggle('on',!!st.heat);
 $('cRazg').classList.toggle('on',!!st.razg);
 $('cWater').classList.toggle('on',!!st.water);
 $('cValve').classList.toggle('on',!!st.valve);
 const tsarT=$('svgTsar');
 if(sc===2)tsarT.classList.add('blink');else tsarT.classList.remove('blink');
 const stabOk=st.stabTemp>-100;
 const showStab=(sc===3)&&stabOk,showWork=sc===6;
 $('stabBox').style.display=showStab?'':'none';
 if(showStab)$('svgStab').textContent='['+st.stabTemp.toFixed(1)+']';
 $('workBox').style.display=showWork?'':'none';
 if(showWork){
  const cut=(typeof st.bodyCutTemp==='number')?st.bodyCutTemp:(cfg?cfg.bodyCutTemp:0);
  $('svgWork').textContent='['+cut.toFixed(1)+']';
 }
 const stE=$('state');stE.textContent=st.stName;
 stE.className='state'+(sc===8?' err':'');
 $('demoPill').classList.toggle('hidden',!st.demo);
 const pulse=!!st.pulse,vlock=!!st.valveLock;
 $('valveDot').setAttribute('fill',vlock?'#5a6a7a':(st.valve?(pulse?'#a855f7':'#2ecc71'):'#ff4136'));
 $('valveBtn').style.opacity=vlock?0.45:1;
 $('wValveDot').setAttribute('fill',st.water?'#2ecc71':'#ff4136');
 $('qWater').classList.toggle('on',!!st.water);
 $('qValve').classList.toggle('on',!!st.valve);
 $('qValve').classList.toggle('dis',vlock);
 const headsTap=(sc===5)&&vlock;
 const pouring=(sc===5||sc===6)&&(st.valve||headsTap);
 const heads=(sc===5);
 const pourCol=heads?(LIGHT?'#128a4b':'#2ecc71'):(LIGHT?'#c98a00':'#ffd24d');
 const fl=$('flow');
 fl.setAttribute('stroke',pourCol);
 fl.setAttribute('stroke-width',heads?1.4:2);
 fl.classList.toggle('slow',heads);
 fl.classList.toggle('on',pouring);
 const cs=$('cupStage');
 if(sc===5||sc===6){cs.style.display='';cs.textContent=heads?'головы':'тело';
  cs.setAttribute('fill',pourCol);}
 else cs.style.display='none';
 const showCnt=pulse&&(sc===5||sc===6);
 const vt=$('valveCntTop'),vbt=$('valveCntBot');
 const pt=(typeof st.pulseTenths==='number')?st.pulseTenths:0;
 if(showCnt&&st.valve&&pt>0){vt.style.display='';vt.textContent=(pt/10).toFixed(1);}
 else vt.style.display='none';
 if(showCnt&&!st.valve&&pt>0){vbt.style.display='';vbt.textContent=(pt/10).toFixed(1);}
 else vbt.style.display='none';
 $('waterWarnTxt').style.display=st.waterWarn?'':'none';
 const walarm=!!st.waterWarn;
 const wc=st.water?'#2ea8e0':'#3a4a5a';
 ['wIn','wOut'].forEach(id=>{$(id).setAttribute('stroke',wc);
  $(id).classList.toggle('on',st.water);});
 $('ten1').setAttribute('stroke',st.heat?'#2ecc71':'#5a6a7a');
 const t2=$('ten2');
 if(st.razg){t2.setAttribute('stroke','#ff6b6b');t2.classList.add('blink');}
 else{t2.setAttribute('stroke','#5a6a7a');t2.classList.remove('blink');}
 const hb=$('hornBody');
 hb.setAttribute('fill',(st.buzzer||walarm)?'#ff4136':'#3a4a5a');
 hb.classList.toggle('blink',!!st.buzzer||walarm);
 const hw=$('hornWaves');
 hw.setAttribute('stroke',(st.buzzer||walarm)?'#ff4136':'#3a4a5a');
 hw.style.opacity=(st.buzzer||walarm)?1:.35;
 if(!webMute&&cfg&&typeof st.sig==='number'&&st.sig>=0&&
    typeof st.sigSeq==='number'&&st.sigSeq!==prevSeq){
  ensureAudio();
  if(st.sig===10)beeps(2,300,200);
  else beeps(cfg.sigCount[st.sig],cfg.sigLong[st.sig]?1000:300,cfg.sigLong[st.sig]?400:200);
  prevSeq=st.sigSeq;
 }
 if(!webMute&&st.waterWarn){const nw=Date.now();
  if(!wwBeepAt||nw-wwBeepAt>1600){wwBeepAt=nw;ensureAudio();tone(600);}}
 badge('pHbg','pHeat',st.heat,'#2ecc71');
 badge('pRbg','pRazg',st.razg,'#ff6b6b');
 badge('pWbg','pWater',st.water,'#2ea8e0');
 badge('pVbg','pValve',st.valve,'#2ecc71');
 let nl='Разогрев',nd=false;
 if(sc===0)nl='Разогрев';
 else if(sc===1)nl='Работа на себя';
 else if(sc===2||sc===3||sc===4)nl='Отбор голов';
 else if(sc===5)nl='Отбор тела';
 else if(sc===6)nl='Завершить';
 else nd=true;
 const bn=$('bNext');bn.textContent=nl;bn.className='btn next'+(nd?' dis':'');
 $('bStop').className='btn'+((sc>=1&&sc<=8)?'':' dis');
 $('bReset').className='btn'+(sc===8?' err':' dis');
 const i=[];
 if(st.demo)i.push('Демо-режим: температуры имитируются, ТЭН не включается физически');
 if(st.valveLock)i.push(sc===5
  ?'Режим «Кран»: головы отбираются краном, соленоид закрыт'
  :'Режим «Кран»: клапан отбора закрыт, заработает только в отборе тела');
 if(st.lost.length)i.push('<span class="lost">Датчик потерян: '+st.lost.join(', ')+'</span>');
 if(st.waterWarn)i.push('<span class="lost">Откройте воду вручную — температура в кубе достигла порога!</span>');
 if(sc===8)i.push(st.emR===1?'Аварийная температура ТСА — сбросьте аварию!'
  :st.emR===2?'Датчик ТСА не отвечает — аварийный стоп!'
  :'Датчик куба не отвечает — аварийный стоп!');
 if(st.emWaterLeft>0)i.push('Вода будет отключена через '+st.emWaterLeft+' сек');
 if((sc===5||sc===6)&&st.tsargaLost)i.push('Датчик царги не отвечает — клапан закрыт!');
 if(sc===4&&st.waitWarn)i.push('Давно ждём команду «Отбор Голов»!');
 if(sc===2&&cfg){const need=cfg.stabHoldMin*60;
  const sp=(typeof st.stabSpread==='number')?st.stabSpread.toFixed(2)+'\u00B0':'—';
  i.push('Подбор: окно '+Math.min(st.stabAge||0,need)+'/'+need+' с · разброс '+sp+
   ' · допуск ±'+cfg.stabTol+'\u00B0');}
 if(sc===3)i.push('Работа на себя: осталось '+fT(st.timerLeft));
 if(sc===6&&cfg)i.push('Порог сработки: '+(+cfg.bodyCutTemp).toFixed(1)+'\u00B0 · гистерезис '+(+cfg.hyst).toFixed(1)+'\u00B0');
 if(st.trips>0&&(sc===6||sc===7))i.push('Сработок клапана: '+st.trips+' из '+st.maxTrips);
 const ho=(cfg?cfg.heatOffMin:15)*60,wo=(cfg?cfg.waterOffDelaySec:60);
 if(sc===7&&!st.heatStopped)i.push('ТЭН отключится через '+
  Math.max(1,Math.ceil((ho-st.finSec)/60))+' мин');
 if(sc===7&&st.heatStopped&&st.water)i.push('Вода отключится через '+
  Math.max(1,Math.ceil(ho+wo-st.finSec))+' сек');
 if(st.apMode)i.push('Точка доступа "Sinigal" активна (пароль sinigal1234)');
 if(!i.length)i.push('Система готова. Нажмите «Разогрев», чтобы начать процесс.');
 $('info').innerHTML=i.join('<br>');
 $('mProc').textContent=st.procSec>0?fT(st.procSec):'--:--';
 $('mOp').textContent=st.opSec>0?fT(st.opSec):'--:--';
 $('mTrips').textContent=st.trips+' / '+(cfg?cfg.maxTrips:st.maxTrips);
 $('procTime').textContent='Время процесса: '+(st.procSec>0?fT(st.procSec):'--')+
  '   Время операции: '+(st.opSec>0?fT(st.opSec):'--');
 let pct=0;
 if(sc===1&&cfg)pct=Math.max(0,Math.min(100,(st.tCube-20)/Math.max(1,cfg.cubeEndTemp-20)*100));
 else if(sc===3&&cfg&&cfg.stabMin>0)pct=(1-Math.max(0,st.timerLeft)/(cfg.stabMin*60))*100;
 else if(sc===6&&cfg)pct=st.trips/Math.max(1,cfg.maxTrips)*100;
 else if(sc===7)pct=100;
 else if(sc===2)pct=15;else if(sc===4)pct=55;else if(sc===5)pct=70;
 pct=Math.max(0,Math.min(100,pct));
 $('barFill').style.width=pct+'%';
 $('barPct').textContent=Math.round(pct)+'%';
 if(sc!==pourStage){pourStage=sc;cupLevel=0;}
 if(pouring){cupLevel+=(heads?0.0075:0.015);if(cupLevel>=1)cupLevel=0;}
 cupPour=pouring;cupHeads=heads;
 $('cupLiquid').setAttribute('fill',pourCol);
 $('cupSurface').setAttribute('stroke',heads?(LIGHT?'#0f7a43':'#9df5c4'):(LIGHT?'#8a5c00':'#fff0b8'));
 if(cfg&&!Object.keys(pendVals).length){
  if(typeof st.bodyCutTemp==='number'&&Math.abs(st.bodyCutTemp-cfg.bodyCutTemp)>0.001){
   cfg.bodyCutTemp=st.bodyCutTemp;syncQuick();summaries();
   const f=$('f_bodyCutTemp');if(f)f.value=cfg.bodyCutTemp;}
 }
}
async function poll(){st=await api('/api/status');
 if(st&&st.fw&&st.fw!==fwShown){fwShown=st.fw;
  $('fwVer').textContent='Синигал · прошивка '+st.fw+(st.build?' · сборка '+st.build:'');}
 render();}
/* ================= СТАРТ ================= */
accLoad();
let savedTheme='copper';
try{savedTheme=localStorage.getItem('sin_theme')||'copper';
    customBg=localStorage.getItem('sin_bg')||'';}catch(e){}
applyTheme(savedTheme,true);
buildThemes();markThemes();
ACC_KEYS.forEach(accPaint);accCount();
initAnims();cupInit();muteSync();fsSync();
if(IS_IOS&&!isStandalone()&&!fsCan()&&!hasBridge())$('iosHint').classList.remove('hidden');
slide('sHeat','cubeEndTemp',1,'f_cubeEndTemp');
slide('sWater','waterOnTemp',1,'f_waterOnTemp');
slide('sStab','stabMin',0,'f_stabMin');
[].forEach.call($('segFlow').children,b=>b.addEventListener('click',()=>{
 if(!cfg)return;
 const v=+b.dataset.v;
 if((cfg.flowMode?1:0)===v)return;
 cfg.flowMode=v;
 const fm=$('f_flowMode');if(fm)fm.value=v?'1':'0';
 queue('flowMode',v);syncQuick();summaries();syncFlowMode();
 ensureAudio();tone(70,v?1700:1100);
}));
loadCfg();loadSensors();poll();
setInterval(poll,350);
$('f_autoWater').onchange=function(){syncWaterField();summaries();};
$('f_flowMode').onchange=function(){
 if(cfg){cfg.flowMode=$('f_flowMode').value==='1'?1:0;syncQuick();}
 syncFlowMode();summaries();};
$('f_staticIp').onchange=function(){ if(this.checked&&st){
 if(st.curIp)$('f_ip').value=st.curIp;
 if(st.curGw)$('f_gw').value=st.curGw;
 if(st.curMask)$('f_mask').value=st.curMask; } summaries();};
$('bgPick').addEventListener('input',e=>bgSet(e.target.value));
const FMAP={f_cubeEndTemp:'cubeEndTemp',f_waterOnTemp:'waterOnTemp',f_stabTol:'stabTol',
 f_stabHoldMin:'stabHoldMin',f_stabMin:'stabMin',f_bodyCutTemp:'bodyCutTemp',f_hyst:'hyst',
 f_maxTrips:'maxTrips',f_heatOffMin:'heatOffMin',f_waterOffDelay:'waterOffDelaySec',
 f_tsaEmerg:'tsaEmerg',f_tsaWarn:'tsaWarn',f_demo:'demo',f_sndBuzzer:'sndOnBuzzer',
 f_sndWeb:'sndOnWeb',f_lostEmerg:'lostEmerg',f_autoFlow:'autoFlow',f_rHeat:'rHeat'};
Object.keys(FMAP).forEach(id=>{const e=$(id);
 if(e)e.addEventListener('change',()=>{
  if(!cfg)return;
  const k=FMAP[id];
  cfg[k]=(e.type==='checkbox')?(e.checked?1:0):+e.value;
  summaries();syncQuick();
 });});
document.addEventListener('keydown',e=>{if(e.key==='Escape')expClose();});
let wl=null;
async function keepAwake(){
 try{ if('wakeLock' in navigator && !wl){ wl=await navigator.wakeLock.request('screen');
  wl.addEventListener('release',()=>{wl=null;}); } }catch(e){}
}
document.addEventListener('visibilitychange',()=>{ if(!document.hidden) keepAwake(); });
setInterval(()=>{ if(st && st.sc>=1 && st.sc<=7) keepAwake(); },5000);
window.addEventListener('resize',()=>{refreshAcc();fsSync();});
window.addEventListener('orientationchange',()=>setTimeout(()=>{refreshAcc();fsSync();},250));
</script></body></html>
)rawliteral";

// ================= PWA: МАНИФЕСТ И ИКОНКИ =================
const char MANIFEST[] PROGMEM = R"rawliteral({
"id":"/",
"name":"Синигал — контроллер колонны",
"short_name":"Синигал",
"description":"Управление ректификационной колонной",
"start_url":"/",
"scope":"/",
"display":"standalone",
"display_override":["fullscreen","standalone","minimal-ui"],
"orientation":"any",
"background_color":"#0f1420",
"theme_color":"#0f1420",
"icons":[
{"src":"/icon.svg","sizes":"any","type":"image/svg+xml","purpose":"any"},
{"src":"/icon-maskable.svg","sizes":"any","type":"image/svg+xml","purpose":"maskable"}
]
})rawliteral";

const char ICON_SVG[] PROGMEM = R"rawliteral(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">
<rect width="512" height="512" rx="96" fill="#0f1420"/>
<rect x="228" y="112" width="56" height="208" rx="10" fill="#b87333"/>
<rect x="236" y="146" width="40" height="72" rx="6" fill="#1e2a3d" stroke="#8899aa" stroke-width="4"/>
<circle cx="256" cy="182" r="15" fill="#35c4e8"/>
<path d="M284 252h58v66" stroke="#2ecc71" stroke-width="10" fill="none" stroke-linecap="round"/>
<rect x="158" y="320" width="196" height="90" rx="16" fill="#e8a33d"/>
<rect x="176" y="352" width="160" height="46" rx="10" fill="#5aa9e6" fill-opacity=".55"/>
</svg>)rawliteral";

const char ICON_MASK[] PROGMEM = R"rawliteral(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512">
<rect width="512" height="512" fill="#0f1420"/>
<g transform="translate(256 256) scale(0.72) translate(-256 -256)">
<rect x="228" y="112" width="56" height="208" rx="10" fill="#b87333"/>
<rect x="236" y="146" width="40" height="72" rx="6" fill="#1e2a3d" stroke="#8899aa" stroke-width="4"/>
<circle cx="256" cy="182" r="15" fill="#35c4e8"/>
<path d="M284 252h58v66" stroke="#2ecc71" stroke-width="10" fill="none" stroke-linecap="round"/>
<rect x="158" y="320" width="196" height="90" rx="16" fill="#e8a33d"/>
<rect x="176" y="352" width="160" height="46" rx="10" fill="#5aa9e6" fill-opacity=".55"/>
</g>
</svg>)rawliteral";

void handleManifest() {
  server.sendHeader("Cache-Control", "public,max-age=3600");
  server.send_P(200, "application/manifest+json", MANIFEST);
}
void handleIcon() {
  server.sendHeader("Cache-Control", "public,max-age=86400");
  server.send_P(200, "image/svg+xml", ICON_SVG);
}
void handleIconMask() {
  server.sendHeader("Cache-Control", "public,max-age=86400");
  server.send_P(200, "image/svg+xml", ICON_MASK);
}

IPAddress cfgIp(const uint8_t*a){ return IPAddress(a[0],a[1],a[2],a[3]); }
String ipStr(const uint8_t*a){
  char b[16]; snprintf(b,sizeof(b),"%u.%u.%u.%u",a[0],a[1],a[2],a[3]); return String(b);
}
bool parseIp(const String&v, uint8_t*out){
  unsigned a,b,c,d;
  if (sscanf(v.c_str(), "%u.%u.%u.%u", &a,&b,&c,&d)!=4) return false;
  if (a>255||b>255||c>255||d>255) return false;
  out[0]=a; out[1]=b; out[2]=c; out[3]=d; return true;
}

String fmtAddr(const uint8_t*a) {
  char b[32];
  snprintf(b, sizeof(b), "%02X %02X %02X %02X %02X %02X %02X %02X",
           a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
  return String(b);
}
String addrJson(const uint8_t*a) {
  return addrZero(a)?String("auto"):fmtAddr(a);
}
void parseAddr(String v, uint8_t*out) {
  memset(out, 0, 8);
  if (v == "auto")return;
  v.replace(" ", "");
  if (v.length() < 16)return;
  for (int i = 0; i < 8; i++)out[i] =(uint8_t)strtol(v.substring(i*2, i*2 + 2).c_str(), 0, 16);
}
void handleRoot() {
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/html", "");
  server.sendContent_P(P1);
  server.sendContent_P(P2);
  server.sendContent_P(P3);
  server.sendContent("");
}
void handleStatus() {
  uint32_t now = millis();
  String s = "{";
  s += "\"sc\":" + String((int)sc);
  s += ",\"stName\":\"" + String(stNames[sc]) + "\"";
  s += ",\"emR\":" + String((int)emR);
  s += ",\"heat\":" + String(heat?"1":"0");
  s += ",\"razg\":" + String(razg?"1":"0");
  s += ",\"valve\":" + String(valve?"1":"0");
  s += ",\"water\":" + String(water?"1":"0");
  s += ",\"tCube\":" +(sOk[0]?String(tCube, 1):String("null"));
  s += ",\"tTsarga\":" +(sOk[1]?String(tTsarga, 1):String("null"));
  s += ",\"tTsa\":" +(sOk[2]?String(tTsa, 1):String("null"));
  s += ",\"lost\":[";
  {
    const char* sn[3] = {"Куб", "Царга", "ТСА"}; bool f = false;
    for (int i = 0; i < 3; i++)if (!sOk[i] && sEver[i] && now - lostAt[i] > 2000) {
      if (f)s += ","; s += "\"" + String(sn[i]) + "\""; f = true;}
  }
  s += "]";
  s += ",\"procSec\":" + String((unsigned long)procSec);
  s += ",\"opSec\":" + String((unsigned long)opSec);
  s += ",\"stabTemp\":" +(stabTemp >-100?String(stabTemp, 1):String("-127"));
  s += ",\"stabSpread\":" +(stabSpread >= 0?String(stabSpread, 2):String("null"));
  s += ",\"stabAge\":" + String((unsigned long)stabAge);
  int tl =(timerSec <(uint32_t)cfg.stabMin*60)?cfg.stabMin*60 -(int)timerSec:0;
  s += ",\"timerLeft\":" + String(tl);
  s += ",\"waitWarn\":" + String(waitWarn?"1":"0");
  s += ",\"trips\":" + String(trips);
  s += ",\"maxTrips\":" + String(cfg.maxTrips);
  s += ",\"bodyCutTemp\":" + String(cfg.bodyCutTemp, 1);
  s += ",\"finSec\":" + String((unsigned long)finSec);
  s += ",\"heatStopped\":" + String(heatStopped?"1":"0");
  s += ",\"tsargaLost\":" + String(tsargaLost?"1":"0");
  s += ",\"buzzer\":" + String(buzzActive?"1":"0");
  bool sigFresh =(curSig != 255) &&(now - curSigAt < 3000);
  s += ",\"sig\":" +(sigFresh?String((int)curSig):String("-1"));
  s += ",\"sigSeq\":" + String(sigSeq);
  s += ",\"pulse\":" + String((cfg.flowMode == 1 && sc >= ST_HEADS && sc <= ST_BODY)?"1":"0");
  s += ",\"pulseTenths\":" + String((unsigned long)(pulseMsLeft / 100));
  s += ",\"waterWarn\":" + String(waterWarn?"1":"0");
  int ewl = 0;
  if (emWaterRun && water) {
    uint32_t elapsed = now - emWaterStart;
    if (elapsed < 30000) ewl =(30000 - elapsed) / 1000;
  }
  s += ",\"emWaterLeft\":" + String(ewl);
  s += ",\"apMode\":" + String(apMode?"1":"0");
  s += ",\"demo\":" + String(cfg.demo?"1":"0");
  s += ",\"valveLock\":" + String(valveLocked()?"1":"0");
  s += ",\"curIp\":\"" + (apMode?WiFi.softAPIP().toString():WiFi.localIP().toString()) + "\"";
  s += ",\"curGw\":\"" + WiFi.gatewayIP().toString() + "\"";
  s += ",\"curMask\":\"" + WiFi.subnetMask().toString() + "\"";
  s += ",\"fw\":\"" + String(FW_VERSION) + "\"";
  s += ",\"build\":\"" + buildDate() + "\"";
  s += "}";
  server.send(200, "application/json", s);
}
void handleCfg() {
  String s = "{";
  s += "\"cubeEndTemp\":" + String(cfg.cubeEndTemp, 1);
  s += ",\"waterOnTemp\":" + String(cfg.waterOnTemp, 1);
  s += ",\"stabTol\":" + String(cfg.stabTol, 1);
  s += ",\"stabHoldMin\":" + String(cfg.stabHoldMin);
  s += ",\"stabMin\":" + String(cfg.stabMin);
  s += ",\"bodyCutTemp\":" + String(cfg.bodyCutTemp, 1);
  s += ",\"hyst\":" + String(cfg.hyst, 1);
  s += ",\"maxTrips\":" + String(cfg.maxTrips);
  s += ",\"heatOffMin\":" + String(cfg.heatOffMin);
  s += ",\"waterOffDelaySec\":" + String(cfg.waterOffDelaySec);
  s += ",\"tsaEmerg\":" + String(cfg.tsaEmerg, 1);
  s += ",\"tsaWarn\":" + String(cfg.tsaWarn, 1);
  s += ",\"sndOnBuzzer\":" + String(cfg.sndOnBuzzer?"true":"false");
  s += ",\"sndOnWeb\":" + String(cfg.sndOnWeb?"true":"false");
  s += ",\"lostEmerg\":" + String(cfg.lostEmerg?"true":"false");
  s += ",\"autoWater\":" + String(cfg.autoWater?"true":"false");
  s += ",\"autoFlow\":" + String(cfg.autoFlow?"true":"false");
  s += ",\"flowMode\":" + String(cfg.flowMode);
  s += ",\"headOpenSec\":" + String(cfg.headOpenSec);
  s += ",\"headCloseSec\":" + String(cfg.headCloseSec);
  s += ",\"bodyOpenSec\":" + String(cfg.bodyOpenSec);
  s += ",\"bodyCloseSec\":" + String(cfg.bodyCloseSec);
  s += ",\"buzzTone\":" + String(buzzFreq());
  s += ",\"sigOn\":["; for (int k = 0; k < 10; k++) { if (k)s += ","; s += String(cfg.sigOn[k]); } s += "]";
  s += ",\"sigCount\":["; for (int k = 0; k < 10; k++) { if (k)s += ","; s += String(cfg.sigCount[k]); } s += "]";
  s += ",\"sigLong\":["; for (int k = 0; k < 10; k++) { if (k)s += ","; s += String(cfg.sigLong[k]); } s += "]";
  s += ",\"cubeAddr\":\"" + addrJson(cfg.aCube) + "\"";
  s += ",\"tsargaAddr\":\"" + addrJson(cfg.aTsarga) + "\"";
  s += ",\"tsaAddr\":\"" + addrJson(cfg.aTsa) + "\"";
  s += ",\"rHeat\":" + String(cfg.rHeat?"true":"false");
  s += ",\"rRazg\":" + String(cfg.rRazg?"true":"false");
  s += ",\"rValve\":" + String(cfg.rValve?"true":"false");
  s += ",\"rWater\":" + String(cfg.rWater?"true":"false");
  s += ",\"demo\":" + String(cfg.demo?"true":"false");
  s += ",\"staticIp\":" + String(cfg.staticIp?"true":"false");
  s += ",\"ip\":\"" + ipStr(cfg.ip) + "\"";
  s += ",\"gw\":\"" + ipStr(cfg.gw) + "\"";
  s += ",\"mask\":\"" + ipStr(cfg.mask) + "\"";
  s += "}";
  server.send(200, "application/json", s);
}
void handleSensors() {
  discoverSensors();
  String s = "{\"count\":" + String(devCount) + ",\"addrs\":[";
  for (uint8_t i = 0; i<devCount; i++) { if (i)s += ","; s += "\"" + fmtAddr(devAddrs[i]) + "\""; }
  s += "]}";
  server.send(200, "application/json", s);
}
void handleCmd() {
  handleCmdArg(server.arg("d"));
  server.send(200, "text/plain", "ok");
}
void handleSave() {
  if (server.hasArg("cubeEndTemp")) { float v = server.arg("cubeEndTemp").toFloat();
    cfg.cubeEndTemp =(v >= 20 && v <= 150)?v:78.5;}
  if (server.hasArg("waterOnTemp")) { float v = server.arg("waterOnTemp").toFloat();
    cfg.waterOnTemp =(v >= 20 && v<cfg.cubeEndTemp)?v:(cfg.cubeEndTemp - 5);}
  if (server.hasArg("stabTol")) { float v = server.arg("stabTol").toFloat();
    cfg.stabTol =(v > 0 && v <= 5)?v:0.3;}
  if (server.hasArg("stabHoldMin")) { int v = server.arg("stabHoldMin").toInt();
    cfg.stabHoldMin =(v >= 1 && v <= 5)?v:3;}
  if (server.hasArg("stabMin")) { int v = server.arg("stabMin").toInt();
    cfg.stabMin =(v >= 1 && v <= 600)?v:30;}
  if (server.hasArg("bodyCutTemp")) { float v = server.arg("bodyCutTemp").toFloat();
    cfg.bodyCutTemp =(v >= 20 && v <= 150)?v:79;}
  if (server.hasArg("hyst")) { float v = server.arg("hyst").toFloat();
    cfg.hyst =(v > 0 && v <= 5)?v:0.4;}
  if (server.hasArg("maxTrips")) { int v = server.arg("maxTrips").toInt();
    cfg.maxTrips =(v >= 1 && v <= 20)?v:3;}
  if (server.hasArg("heatOffMin")) { int v = server.arg("heatOffMin").toInt();
    cfg.heatOffMin =(v >= 1 && v <= 600)?v:15;}
  if (server.hasArg("waterOffDelay")) { int v = server.arg("waterOffDelay").toInt();
    cfg.waterOffDelaySec =(v >= 0 && v <= 600)?v:60;}
  if (server.hasArg("tsaEmerg")) { float v = server.arg("tsaEmerg").toFloat();
    cfg.tsaEmerg =(v >= 20 && v <= 110)?v:60;}
  if (server.hasArg("tsaWarn")) { float v = server.arg("tsaWarn").toFloat();
    cfg.tsaWarn =(v >= 20 && v <= 110)?v:55.0;}
  if (server.hasArg("flowMode")) {
    uint8_t nm = server.arg("flowMode") == "1";
    if (nm != cfg.flowMode && nm == 0 && sc != ST_BODY) valve = false;
    cfg.flowMode = nm;
  }
  if (server.hasArg("headOpen")) { int v = server.arg("headOpen").toInt();
    cfg.headOpenSec =(v >= 1 && v <= 600)?v:10;}
  if (server.hasArg("headClose")) { int v = server.arg("headClose").toInt();
    cfg.headCloseSec =(v >= 1 && v <= 600)?v:5;}
  if (server.hasArg("bodyOpen")) { int v = server.arg("bodyOpen").toInt();
    cfg.bodyOpenSec =(v >= 1 && v <= 600)?v:10;}
  if (server.hasArg("bodyClose")) { int v = server.arg("bodyClose").toInt();
    cfg.bodyCloseSec =(v >= 1 && v <= 600)?v:5;}
  if (server.hasArg("buzzTone"))setBuzzFreq(server.arg("buzzTone").toInt());
  if (server.hasArg("rHeat")) cfg.rHeat = server.arg("rHeat") == "1";
  if (server.hasArg("rRazg")) cfg.rRazg = server.arg("rRazg") == "1";
  if (server.hasArg("rValve"))cfg.rValve = server.arg("rValve") == "1";
  if (server.hasArg("rWater"))cfg.rWater = server.arg("rWater") == "1";
  if (server.hasArg("demo")) cfg.demo = server.arg("demo") == "1";
  if (server.hasArg("sndOnBuzzer")) cfg.sndOnBuzzer = server.arg("sndOnBuzzer") == "1";
  if (server.hasArg("sndOnWeb"))    cfg.sndOnWeb    = server.arg("sndOnWeb") == "1";
  if (server.hasArg("lostEmerg"))   cfg.lostEmerg   = server.arg("lostEmerg") == "1";
  if (server.hasArg("autoWater"))   cfg.autoWater   = server.arg("autoWater") == "1";
  if (server.hasArg("autoFlow"))    cfg.autoFlow    = server.arg("autoFlow") == "1";
  if (!cfg.sndOnBuzzer) { buzzActive = false; buzzOff(); }
  for (int k = 0; k < 10; k++) {
    String ks = String(k);
    if (server.hasArg("sigOn" + ks))    cfg.sigOn[k] = server.arg("sigOn" + ks) == "1";
    if (server.hasArg("sigCount" + ks)) { int c = server.arg("sigCount" + ks).toInt();
      cfg.sigCount[k] =(c >= 1 && c <= 10)?c:1; }
    if (server.hasArg("sigLong" + ks))  cfg.sigLong[k] = server.arg("sigLong" + ks) == "1";
  }
  if (server.hasArg("cubeAddr"))parseAddr(server.arg("cubeAddr"), cfg.aCube);
  if (server.hasArg("tsargaAddr"))parseAddr(server.arg("tsargaAddr"), cfg.aTsarga);
  if (server.hasArg("tsaAddr"))parseAddr(server.arg("tsaAddr"), cfg.aTsa);
  if (server.hasArg("staticIp")) cfg.staticIp = server.arg("staticIp") == "1";
  { uint8_t t[4];
    if (server.hasArg("ip")   && parseIp(server.arg("ip"),   t)) memcpy(cfg.ip,   t, 4);
    if (server.hasArg("gw")   && parseIp(server.arg("gw"),   t)) memcpy(cfg.gw,   t, 4);
    if (server.hasArg("mask") && parseIp(server.arg("mask"), t)) memcpy(cfg.mask, t, 4);
  }
  saveCfg();
  server.send(200, "text/plain", "ok");
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_HEAT, OUTPUT); pinMode(PIN_RAZG, OUTPUT);
  pinMode(PIN_VALVE, OUTPUT); pinMode(PIN_WATER, OUTPUT);
  pinMode(PIN_BUZZ, OUTPUT);
  buzzOff();
  EEPROM.begin(512);
  loadCfg();
  applyOutputs();
  ds.setWaitForConversion(false);
  discoverSensors();
  WiFi.hostname("sinigal");
  WiFi.mode(WIFI_STA);
  if (cfg.staticIp) {
    WiFi.config(cfgIp(cfg.ip), cfgIp(cfg.gw), cfgIp(cfg.mask), cfgIp(cfg.gw));
    Serial.println(String("Статический IP: ") + ipStr(cfg.ip));
  }
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) { delay(100); Serial.print('.'); }
  if (WiFi.status() != WL_CONNECTED && cfg.staticIp) {
    Serial.println("\nСтатический IP не подключился, пробую DHCP");
    WiFi.config(IPAddress(0,0,0,0), IPAddress(0,0,0,0), IPAddress(0,0,0,0));
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 10000) { delay(100); Serial.print('.'); }
  }
  Serial.println();
  if (WiFi.status() != WL_CONNECTED) {
    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_NAME, AP_PASS);
    apMode = true;
    Serial.print("AP: "); Serial.println(WiFi.softAPIP());
  } else {
    Serial.print("IP: "); Serial.println(WiFi.localIP());
  }
  if (MDNS.begin("sinigal"))MDNS.addService("http", "tcp", 80);
  server.on("/", handleRoot);
  server.on("/manifest.json", handleManifest);
  server.on("/icon.svg", handleIcon);
  server.on("/icon-maskable.svg", handleIconMask);
  server.on("/api/status", handleStatus);
  server.on("/api/cfg", handleCfg);
  server.on("/api/sensors", handleSensors);
  server.on("/api/cmd", handleCmd);
  server.on("/api/save", handleSave);
  server.onNotFound([]() { server.send(404, "text/plain", "not found"); });
  server.begin();
  Serial.println(String("Синигал готов · прошивка ") + FW_VERSION + " · сборка " + buildDate());
  ArduinoOTA.setHostname("sinigal");
  ArduinoOTA.onStart([]() {
    if (sc >= 1 && sc <= 7) {
      ArduinoOTA.end();
      Serial.println("OTA отклонено: идёт процесс");
      return;
    }
    heat = razg = valve = false; water = false;
    buzzActive = false; buzzOff();
    applyOutputs();
    Serial.println("OTA начата");
  });
  ArduinoOTA.onEnd([]() { Serial.println("OTA завершена"); });
  ArduinoOTA.begin();
}

uint32_t prevMs = 0, secAcc = 0;
void loop() {
  if (rebootAt && millis() >= rebootAt) { buzzOff(); ESP.restart(); }
  if (!apMode && WiFi.status() != WL_CONNECTED) {
    WiFi.reconnect();
  }
  ArduinoOTA.handle();
  server.handleClient();
  MDNS.update();
  buzzerTask();
  pollSensors();
  uint32_t now = millis();
  uint32_t dt = now - prevMs; prevMs = now;
  if (dt > 1000) dt = 1000;
  if (cfg.flowMode == 1 &&(sc == ST_HEADS || sc == ST_BODY) && sOk[1])
    pulseUpdate(dt, sc == ST_BODY);
  secAcc += dt;
  while (secAcc >= 1000) { secAcc -= 1000; logicSecond(); }
  applyOutputs();
}