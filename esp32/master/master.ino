// 마스터: 모듈 상태를 모아 Firebase에 올리고, 관리자 명령을 모듈에 전달한다
// 필요한 라이브러리: ArduinoJson (라이브러리 매니저에서 설치)
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <time.h>
#include <ArduinoJson.h>
#include "protocol.h"
#include "secrets.h"

const char *API_KEY = "AIzaSyCgZrG42xqQfCFtZ4oWbaqbPF6JUMUfTBs";  // 웹 API 키 (공개돼도 되는 값)
const String DOCS = "https://firestore.googleapis.com/v1/projects/library-seat-6bcba/databases/(default)/documents/";

const int MAX_MODULES = 20;                 // ESP-NOW 전송 대상 제한에 맞춤
const unsigned long POLL_EVERY = 15000;     // 관리자 지시 확인 간격
const unsigned long UPLOAD_EVERY = 60000;   // 변화가 없어도 올리는 간격
const unsigned long UPLOAD_GAP = 2000;      // 연속 변화는 묶어서 올리는 최소 간격
const unsigned long OFFLINE_AFTER = 20000;  // 이 시간 동안 소식이 없으면 모듈 끊김
const unsigned long POLL_WATCH = 5000;      // 상세 창을 보는 중일 때 지시 확인 간격 (설정이 빨리 반영되게)
const unsigned long DETAIL_EVERY = 2000;    // 상세 창을 보는 중일 때 상세 값 올리는 간격

const int PIN_LED = 8;  // C3 슈퍼미니 보드의 파란 LED (LOW일 때 켜짐)

struct Module {
  bool used;
  uint8_t mac[6];
  String id;    // MAC 12자리 문자열 (웹·Firebase에서 쓰는 이름)
  String seat;  // 관리자가 할당한 좌석 ("" = 할당 안 됨)
  uint8_t state;
  uint16_t distance;
  String since;  // 지금 상태가 시작된 시각
  unsigned long lastHeard;
  long ack;  // 처리한 마지막 명령 번호
  bool online;
  Msg last;  // 마지막 상태 메시지 전체 (상세 창용: 기준 거리·PIR·설정 등)
  int rssi;  // 마지막 메시지의 신호 세기 dBm
};
Module mods[MAX_MODULES];

// 해제되어 리셋 전까지 무시할 보드
uint8_t ignored[MAX_MODULES][6];
int ignoredCount = 0;

// 수신 콜백에서는 HTTP를 못 쓰므로 큐에 넣고 loop에서 처리
struct Rx {
  uint8_t mac[6];
  Msg msg;
  int8_t rssi;
};
QueueHandle_t rxQueue;

// 관리자가 상세 창으로 보고 있는 모듈 (config/control.watch, until 시각까지만)
String watchId;
long watchUntil = 0;

String token;
unsigned long tokenAt = 0;
long bootEpoch = 0;  // 켜지기 전에 쌓인 명령은 실행하지 않는다
bool dirty = true;   // 올릴 변화가 있음

// ---------- 공통 ----------
String macStr(const uint8_t *m) {
  char b[13];
  snprintf(b, sizeof b, "%02X%02X%02X%02X%02X%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
  return b;
}

String nowIso() {
  time_t t = time(nullptr);
  char b[25];
  strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%SZ", gmtime(&t));
  return b;
}

int request(const char *method, const String &url, const String &body, String &out) {
  WiFiClientSecure c;
  c.setInsecure();
  HTTPClient h;
  h.begin(c, url);
  h.addHeader("Content-Type", "application/json");
  if (token.length()) h.addHeader("Authorization", "Bearer " + token);
  int code = h.sendRequest(method, body);
  out = h.getString();
  h.end();
  return code;
}

bool signIn() {
  token = "";
  String out;
  String body = String("{\"email\":\"") + MASTER_EMAIL + "\",\"password\":\"" + MASTER_PASS + "\",\"returnSecureToken\":true}";
  int code = request("POST", String("https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key=") + API_KEY, body, out);
  if (code != 200) {
    Serial.printf("Firebase 로그인 실패 %d\n", code);
    return false;
  }
  JsonDocument d;
  deserializeJson(d, out);
  token = d["idToken"].as<String>();
  tokenAt = millis();
  Serial.println("Firebase 로그인 성공");
  return true;
}

// ---------- 모듈 목록 ----------
Module *findMod(const uint8_t *mac) {
  for (auto &m : mods)
    if (m.used && !memcmp(m.mac, mac, 6)) return &m;
  return nullptr;
}

void ensurePeer(const uint8_t *mac) {
  if (esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t p = {};
  memcpy(p.peer_addr, mac, 6);
  p.channel = 0;
  esp_now_add_peer(&p);
}

Module *addMod(const uint8_t *mac) {
  for (auto &m : mods) {
    if (m.used) continue;
    m = Module{};
    m.used = true;
    memcpy(m.mac, mac, 6);
    m.id = macStr(mac);
    m.state = ST_FREE;
    m.since = nowIso();
    m.lastHeard = millis();
    m.online = true;
    ensurePeer(mac);
    Serial.printf("새 모듈: %s\n", m.id.c_str());
    dirty = true;
    return &m;
  }
  Serial.println("모듈 목록이 가득 참");
  return nullptr;
}

bool isIgnored(const uint8_t *mac) {
  for (int i = 0; i < ignoredCount; i++)
    if (!memcmp(ignored[i], mac, 6)) return true;
  return false;
}

void unignore(const uint8_t *mac) {
  for (int i = 0; i < ignoredCount; i++)
    if (!memcmp(ignored[i], mac, 6)) {
      memcpy(ignored[i], ignored[--ignoredCount], 6);
      return;
    }
}

void sendTo(const uint8_t *mac, MsgType type) {
  // HERE 응답에는 내 채널을 실어 보낸다 (인접 채널끼리 겹쳐서 모듈이 채널을 잘못 알 수 있음)
  uint8_t ch = type == MSG_HERE ? WiFi.channel() : 0;
  Msg m = {PROTO_VER, (uint8_t)type, ch};
  ensurePeer(mac);
  esp_now_send(mac, (const uint8_t *)&m, sizeof m);
}

// 설정 변경 전달 (모듈이 범위를 맞추고 플래시에 저장)
void sendConfig(const uint8_t *mac, uint16_t diff, uint16_t hold, uint8_t bright) {
  Msg m = {PROTO_VER, MSG_CONFIG};
  m.diffCm = diff;
  m.holdSec = hold;
  m.bright = bright;
  ensurePeer(mac);
  esp_now_send(mac, (const uint8_t *)&m, sizeof m);
}

// 연결 해제: 목록에서 지우고, 리셋 전까지 무시
void forget(Module &m) {
  sendTo(m.mac, MSG_FORGET);
  if (ignoredCount < MAX_MODULES) memcpy(ignored[ignoredCount++], m.mac, 6);
  m.used = false;
  dirty = true;
  Serial.printf("연결 해제: %s\n", m.id.c_str());
}

// ---------- ESP-NOW 수신 ----------
void onRecv(const esp_now_recv_info *info, const uint8_t *data, int len) {
  const uint8_t *mac = info->src_addr;
  if (len != sizeof(Msg)) return;
  Rx r;
  memcpy(r.mac, mac, 6);
  memcpy(&r.msg, data, sizeof(Msg));
  r.rssi = info->rx_ctrl->rssi;
  xQueueSend(rxQueue, &r, 0);  // 큐가 차면 버린다 (다음 신호가 곧 온다)
}

void handleRx(const Rx &r) {
  if (r.msg.ver != PROTO_VER) return;
  if (r.msg.type == MSG_HELLO) {
    unignore(r.mac);  // 리셋한 보드는 다시 받아 준다
    if (!findMod(r.mac)) addMod(r.mac);
    sendTo(r.mac, MSG_HERE);
    return;
  }
  if (r.msg.type != MSG_STATUS) return;
  if (isIgnored(r.mac)) {
    sendTo(r.mac, MSG_FORGET);
    return;
  }
  Module *m = findMod(r.mac);
  if (!m) m = addMod(r.mac);  // 마스터가 재시작한 경우
  if (!m) return;
  m->lastHeard = millis();
  m->distance = r.msg.distance;
  if ((m->last.flags ^ r.msg.flags) & FL_LOCKED) dirty = true;  // 고정·해제는 웹에 바로 표시
  m->last = r.msg;
  m->rssi = r.rssi;
  if (!m->online) {
    m->online = true;
    dirty = true;
  }
  if (m->state != r.msg.state) {
    m->state = r.msg.state;
    m->since = nowIso();
    dirty = true;
  }
}

// ---------- Firebase: 관리자 지시 읽기 (config/control) ----------
void pollControl() {
  String out;
  int code = request("GET", DOCS + "config/control", "", out);
  if (code == 404) return;  // 아직 관리자가 아무것도 안 함
  if (code != 200) {
    Serial.printf("지시 읽기 실패 %d\n", code);
    return;
  }
  JsonDocument d;
  if (deserializeJson(d, out)) return;
  JsonObject assign = d["fields"]["assign"]["mapValue"]["fields"];
  JsonObject cmds = d["fields"]["cmds"]["mapValue"]["fields"];

  // 상세 창: 어느 모듈을 언제까지 보는지
  JsonObject w = d["fields"]["watch"]["mapValue"]["fields"];
  watchId = w["mac"]["stringValue"] | "";
  watchUntil = atol(w["until"]["integerValue"] | "0");

  for (auto &m : mods) {
    if (!m.used) continue;
    String seat = assign[m.id]["stringValue"] | "";
    if (seat != m.seat) {
      m.seat = seat;
      dirty = true;
      Serial.printf("%s → 좌석 '%s'\n", m.id.c_str(), seat.c_str());
    }
    JsonObject c = cmds[m.id]["mapValue"]["fields"];
    if (c.isNull()) continue;
    long seq = atol(c["seq"]["integerValue"] | "0");
    if (seq <= m.ack) continue;
    String action = c["action"]["stringValue"] | "";
    m.ack = seq;
    dirty = true;
    if (seq < bootEpoch) continue;  // 켜지기 전 명령은 처리한 셈 치고 넘어감
    Serial.printf("명령: %s → %s\n", action.c_str(), m.id.c_str());
    if (action == "reset") sendTo(m.mac, MSG_RESET);
    else if (action == "recalibrate") sendTo(m.mac, MSG_CALIBRATE);
    else if (action == "forget") forget(m);
    else if (action == "config")
      sendConfig(m.mac, atol(c["diffCm"]["integerValue"] | "15"), atol(c["holdSec"]["integerValue"] | "60"),
                 atol(c["bright"]["integerValue"] | "10"));
    else if (action == "force") {  // state: 0 빈자리, 1 사용중, 2 자리비움, -1 자동 판정
      long st = atol(c["state"]["integerValue"] | "-1");
      Msg f = {PROTO_VER, MSG_FORCE, (uint8_t)(st >= 0 && st <= ST_AWAY ? st : FORCE_AUTO)};
      ensurePeer(m.mac);
      esp_now_send(m.mac, (const uint8_t *)&f, sizeof f);
    }
  }
}

bool watching() { return watchId.length() && time(nullptr) < watchUntil; }

// ---------- Firebase: 상태 올리기 (live/status) ----------
const char *STATE_NAME[] = {"빈자리", "사용중", "자리비움"};

String strField(const String &v) { return "{\"stringValue\":\"" + v + "\"}"; }
String intField(long v) { return "{\"integerValue\":\"" + String(v) + "\"}"; }
String timeField(const String &v) { return "{\"timestampValue\":\"" + v + "\"}"; }

// 모듈이 몇 대든 문서 하나로 묶어 올린다 (쓰기 횟수를 아끼는 핵심)
void upload() {
  String seats, modules;
  for (auto &m : mods) {
    if (!m.used) continue;
    if (modules.length()) modules += ",";
    modules += "\"" + m.id + "\":{\"mapValue\":{\"fields\":{\"online\":{\"booleanValue\":" + (m.online ? "true" : "false") +
               "},\"ack\":" + intField(m.ack) + "}}}";
    if (!m.seat.length() || !m.online) continue;  // 할당 안 됐거나 끊긴 모듈은 좌석에 안 올림
    if (seats.length()) seats += ",";
    seats += "\"" + m.seat + "\":{\"mapValue\":{\"fields\":{\"state\":" + strField(STATE_NAME[m.state]) +
             ",\"distance\":" + intField(m.distance) + ",\"since\":" + timeField(m.since) + ",\"module\":" + strField(m.id) +
             ",\"locked\":{\"booleanValue\":" + String(m.last.flags & FL_LOCKED ? "true" : "false") + "}}}}";
  }
  String body = "{\"fields\":{\"updatedAt\":" + timeField(nowIso()) +
                ",\"seats\":{\"mapValue\":{\"fields\":{" + seats + "}}}" +
                ",\"modules\":{\"mapValue\":{\"fields\":{" + modules + "}}}}}";
  String out;
  int code = request("PATCH", DOCS + "live/status", body, out);
  Serial.printf("상태 올림 → %d\n", code);
  if (code == 200) dirty = false;
}

// 상세 창용: 보고 있는 모듈 하나의 자세한 값을 live/detail에 올린다
void uploadDetail() {
  Module *m = nullptr;
  for (auto &x : mods)
    if (x.used && x.id == watchId) m = &x;
  String f = "\"module\":" + strField(watchId) + ",\"at\":" + timeField(nowIso());
  if (m && m->online) {
    const Msg &s = m->last;
    f += ",\"online\":{\"booleanValue\":true}";
    f += ",\"state\":" + strField(STATE_NAME[s.state < 3 ? s.state : 0]);
    f += ",\"distance\":" + intField(s.distance) + ",\"baseline\":" + intField(s.baseline);
    f += ",\"pir\":{\"booleanValue\":" + String(s.flags & FL_PIR ? "true" : "false") + "}";
    f += ",\"forced\":{\"booleanValue\":" + String(s.flags & FL_FORCED ? "true" : "false") + "}";
    f += ",\"locked\":{\"booleanValue\":" + String(s.flags & FL_LOCKED ? "true" : "false") + "}";
    f += ",\"motionAgo\":" + intField(s.motionAgo == NO_MOTION ? -1 : s.motionAgo);
    f += ",\"uptime\":" + intField(s.uptime) + ",\"rssi\":" + intField(m->rssi);
    f += ",\"diffCm\":" + intField(s.diffCm) + ",\"holdSec\":" + intField(s.holdSec) + ",\"bright\":" + intField(s.bright);
  } else {
    f += ",\"online\":{\"booleanValue\":false}";
  }
  String out;
  int code = request("PATCH", DOCS + "live/detail", "{\"fields\":{" + f + "}}", out);
  if (code != 200) Serial.printf("상세 올림 실패 %d\n", code);
}

// ---------- 시작 ----------
// 핫스팟에 붙어 있으면 파란불 켜기
void showWifi() { digitalWrite(PIN_LED, WiFi.status() == WL_CONNECTED ? LOW : HIGH); }

void setup() {
  Serial.begin(115200);
  delay(1000);
  rxQueue = xQueueCreate(32, sizeof(Rx));
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, HIGH);  // 접속 전에는 꺼 둠

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);  // 슈퍼미니: 15dBm 이상이면 연결 실패
  while (WiFi.status() != WL_CONNECTED) delay(200);
  WiFi.setSleep(false);  // 절전 모드면 무선이 자주 꺼져 모듈의 ESP-NOW 신호를 놓친다
  showWifi();
  Serial.printf("와이파이 연결: 채널 %d, %d dBm\n", WiFi.channel(), WiFi.RSSI());

  configTime(0, 0, "pool.ntp.org");
  while (time(nullptr) < 1700000000) delay(200);
  bootEpoch = time(nullptr);

  esp_now_init();
  esp_now_register_recv_cb(onRecv);
  while (!signIn()) delay(5000);
  Serial.printf("마스터 준비 완료. MAC %s\n", WiFi.macAddress().c_str());
}

void loop() {
  static unsigned long lastPoll = 0, lastUpload = 0;

  Rx r;
  while (xQueueReceive(rxQueue, &r, 0)) handleRx(r);

  // 소식이 끊긴 모듈 표시
  for (auto &m : mods)
    if (m.used && m.online && millis() - m.lastHeard > OFFLINE_AFTER) {
      m.online = false;
      dirty = true;
    }

  showWifi();
  if (WiFi.status() != WL_CONNECTED) {  // 핫스팟이 끊기면 다시 접속
    // 접속에 1초 넘게 걸리므로, 매번 새로 시작하지 않고 10초마다 한 번만 시도
    static unsigned long lastTry = 0;
    if (millis() - lastTry > 10000) {
      lastTry = millis();
      Serial.println("핫스팟 다시 접속 시도");
      WiFi.reconnect();
    }
    delay(200);
    return;
  }
  if (!token.length() || millis() - tokenAt > 50UL * 60 * 1000) {
    if (!signIn()) {
      delay(5000);
      return;
    }
  }
  if (millis() - lastPoll > (watching() ? POLL_WATCH : POLL_EVERY)) {
    lastPoll = millis();
    pollControl();
  }
  static unsigned long lastDetail = 0;
  if (watching() && millis() - lastDetail > DETAIL_EVERY) {
    lastDetail = millis();
    uploadDetail();
  }
  unsigned long since = millis() - lastUpload;
  if ((dirty && since > UPLOAD_GAP) || since > UPLOAD_EVERY) {
    lastUpload = millis();
    upload();
  }
  delay(10);
}
