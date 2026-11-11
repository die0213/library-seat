// 마스터: 모듈 상태 + 예약 정보를 합쳐 최종 좌석 상태를 정하고,
//         Firebase에 올리며, 모듈에 NeoPixel 색과 관리자 명령을 전달한다
// 필요한 환경: esp32 보드 패키지 3.x, ArduinoJson 7.x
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

const int MAX_MODULES = 20;
const unsigned long POLL_EVERY = 15000;      // 관리자 지시 확인 간격
const unsigned long RES_POLL_EVERY = 5000;   // 예약 확인 간격
const unsigned long UPLOAD_EVERY = 60000;    // 변화가 없어도 올리는 간격
const unsigned long UPLOAD_GAP = 2000;       // 연속 변화는 묶어서 올리는 최소 간격
const unsigned long OFFLINE_AFTER = 20000;   // 이 시간 동안 소식이 없으면 모듈 끊김
const unsigned long LED_REFRESH = 10000;     // LED 명령 재전송 간격
const unsigned long VERIFY_GRACE = 30000;    // 인증 직후 이 시간 동안은 "자리 비었음"으로 종료 처리하지 않음
const long VERIFY_LIMIT = 300;               // 예약 후 본인 인증 제한 (초) = 5분
const long LONG_AWAY_SEC = 30 * 60;          // 자리비움이 이 시간 넘으면 장기 부재 (초)

// 표시 상태별 색 {R,G,B}. LedMode 순서와 같다
const uint8_t COLORS[7][3] = {
  {0, 0, 255},     // 0 빈 자리      파랑
  {0, 150, 0},     // 1 사용중       초록
  {120, 80, 0},    // 2 자리비움     노랑
  {0, 255, 255},   // 3 예약·인증대기 민트
  {128, 0, 255},   // 4 미예약 부정 사용중 보라
  {200, 0, 0},     // 5 장기 부재    빨강
  {50, 50, 50},    // 6 미확인       회색
};
const char *STATE_NAME[] = {"빈자리", "사용중", "자리비움", "예약(인증대기)", "미예약 사용", "장기부재", "미확인"};

struct Module {
  bool used = false;
  uint8_t mac[6] = {};
  String id;    // MAC 12자리 문자열
  String seat;  // 관리자가 할당한 좌석 ("" = 할당 안 됨)
  uint8_t state = ST_FREE;
  uint16_t distance = 0;
  bool present = false;
  bool known = false;  // 상태 신호를 한 번이라도 받았는가
  String since;        // 지금 표시 상태가 시작된 시각
  long stateEpoch = 0; // 모듈 상태(state)가 마지막으로 바뀐 시각 (에포크 초)
  unsigned long lastHeard = 0;
  long ack = 0;        // 처리한 마지막 명령 번호
  bool online = false;
  // 예약
  String resUid;       // 예약자 uid ("" = 예약 없음)
  long resAt = 0;      // 예약 시각 (에포크 초)
  bool verified = false;
  unsigned long verifiedAt = 0;
  // 표시
  uint8_t shown = 255;    // 마지막으로 계산한 표시 상태
  uint8_t ledSent = 255;  // 마지막으로 모듈에 보낸 표시 상태
  unsigned long ledAt = 0;
};
Module mods[MAX_MODULES];

uint8_t ignored[MAX_MODULES][6];
int ignoredCount = 0;

struct Rx {
  uint8_t mac[6];
  Msg msg;
};
QueueHandle_t rxQueue;

String token;
unsigned long tokenAt = 0;
long bootEpoch = 0;
bool dirty = true;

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

// "2026-11-10T05:12:33Z" → 에포크 초 (UTC)
long parseIso(const char *s) {
  struct tm t = {};
  if (sscanf(s, "%d-%d-%dT%d:%d:%d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) != 6) return 0;
  t.tm_year -= 1900;
  t.tm_mon -= 1;
  return mktime(&t);  // configTime(0,0,..)로 TZ가 UTC이므로 그대로 UTC 에포크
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

// ---------- 최종 표시 상태 ----------
uint8_t effective(const Module &m) {
  if (!m.online || !m.known || !m.seat.length()) return LED_UNKNOWN;  // 끊김 / 아직 신호 없음 / 좌석 미할당
  if (!m.resUid.length())                                              // 예약 없음
    return (m.state == ST_FREE && !m.present) ? LED_FREE : LED_ALERT;  // 앉아 있으면 부정 사용
  if (!m.verified) return LED_WAIT;                                    // 예약됨, 인증 전
  if (m.state == ST_AWAY && time(nullptr) - m.stateEpoch > LONG_AWAY_SEC) return LED_LONG;
  return m.state;  // 인증 후에는 모듈이 판단한 상태 그대로
}

// 표시 상태가 바뀌었으면 시각을 갱신하고 업로드 대상으로 표시
void refresh(Module &m) {
  uint8_t e = effective(m);
  if (e != m.shown) {
    m.shown = e;
    m.since = nowIso();
    dirty = true;
  }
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
    m.since = nowIso();
    m.stateEpoch = time(nullptr);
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
  Msg m = {};
  m.ver = PROTO_VER;
  m.type = type;
  ensurePeer(mac);
  esp_now_send(mac, (const uint8_t *)&m, sizeof m);
}

// 표시 색을 모듈에 전달. 상태가 바뀔 때와 주기적으로 재전송 (ESP-NOW는 유실될 수 있음)
void syncLed(Module &m) {
  uint8_t e = m.shown;
  if (m.ledSent == e && millis() - m.ledAt < LED_REFRESH) return;
  Msg x = {};
  x.ver = PROTO_VER;
  x.type = MSG_LED;
  x.led = e;
  x.r = COLORS[e][0];
  x.g = COLORS[e][1];
  x.b = COLORS[e][2];
  ensurePeer(m.mac);
  esp_now_send(m.mac, (const uint8_t *)&x, sizeof x);
  m.ledSent = e;
  m.ledAt = millis();
}

// ---------- 예약 문서 (config/reservations) 쓰기 ----------
// updateMask를 붙여 해당 좌석 필드만 건드린다. 없으면 문서 전체가 덮어써진다
bool clearReservation(const String &seat) {
  if (!seat.length()) return true;
  String out;
  return request("PATCH", DOCS + "config/reservations?updateMask.fieldPaths=" + seat, "{\"fields\":{}}", out) == 200;
}

bool patchVerified(const String &seat) {
  String out;
  String body = "{\"fields\":{\"" + seat + "\":{\"mapValue\":{\"fields\":{\"verified\":{\"booleanValue\":true}}}}}}";
  return request("PATCH", DOCS + "config/reservations?updateMask.fieldPaths=" + seat + ".verified", body, out) == 200;
}

// 연결 해제: 목록에서 지우고, 리셋 전까지 무시
void forget(Module &m) {
  clearReservation(m.seat);
  sendTo(m.mac, MSG_FORGET);
  if (ignoredCount < MAX_MODULES) memcpy(ignored[ignoredCount++], m.mac, 6);
  m.used = false;
  dirty = true;
  Serial.printf("연결 해제: %s\n", m.id.c_str());
}

// ---------- ESP-NOW 수신 ----------
void onRecv(const esp_now_recv_info *info, const uint8_t *data, int len) {
  if (len != sizeof(Msg)) return;
  Rx r;
  memcpy(r.mac, info->src_addr, 6);
  memcpy(&r.msg, data, sizeof(Msg));
  xQueueSend(rxQueue, &r, 0);  // 큐가 차면 버린다 (다음 신호가 곧 온다)
}

void handleRx(const Rx &r) {
  if (r.msg.ver != PROTO_VER) return;

  if (r.msg.type == MSG_HELLO) {
    unignore(r.mac);
    if (!findMod(r.mac)) addMod(r.mac);
    sendTo(r.mac, MSG_HERE);
    return;
  }
  if (isIgnored(r.mac)) {
    sendTo(r.mac, MSG_FORGET);
    return;
  }

  if (r.msg.type == MSG_VERIFY) {  // 본인 인증 버튼
    Module *m = findMod(r.mac);
    if (m && m->resUid.length() && !m->verified) {
      m->verified = true;
      m->verifiedAt = millis();
      Serial.printf("%s 본인 인증 (%s)\n", m->seat.c_str(), m->id.c_str());
      refresh(*m);
      syncLed(*m);
    }
    return;
  }

  if (r.msg.type != MSG_STATUS) return;
  Module *m = findMod(r.mac);
  if (!m) m = addMod(r.mac);  // 마스터가 재시작한 경우
  if (!m) return;
  m->lastHeard = millis();
  m->distance = r.msg.distance;
  m->present = r.msg.present;
  m->known = true;
  if (!m->online) m->online = true;
  if (m->state != r.msg.state) {
    m->state = r.msg.state;
    m->stateEpoch = time(nullptr);
  }
  refresh(*m);
}

// ---------- Firebase: 예약 읽기 (config/reservations) ----------
// 문서 구조: 좌석ID(맵) → { uid: 문자열, at: 타임스탬프, verified: 불리언 }
// 좌석 ID는 영문으로 시작하는 영문·숫자만 쓸 것 (예: A12)
void pollReservations() {
  String out;
  int code = request("GET", DOCS + "config/reservations", "", out);
  if (code != 200 && code != 404) {
    Serial.printf("예약 읽기 실패 %d\n", code);
    return;
  }
  JsonDocument d;
  if (code == 200 && deserializeJson(d, out)) return;
  JsonObject f = d["fields"];
  long now = time(nullptr);

  for (auto &m : mods) {
    if (!m.used) continue;
    if (!m.seat.length()) {
      m.resUid = "";
      m.verified = false;
      continue;
    }
    JsonObject r = f[m.seat]["mapValue"]["fields"];

    if (r.isNull()) {  // 예약 없음 또는 회원이 취소
      m.resUid = "";
      m.resAt = 0;
      m.verified = false;
    } else {
      String uid = r["uid"]["stringValue"] | "";
      long at = parseIso(r["at"]["timestampValue"] | "");
      bool ver = r["verified"]["booleanValue"] | false;

      if (uid != m.resUid || at != m.resAt) {  // 새 예약
        m.resUid = uid;
        m.resAt = at;
        m.verified = ver;
        if (ver) m.verifiedAt = millis();
      } else if (ver && !m.verified) {
        m.verified = true;
        m.verifiedAt = millis();
      }

      if (m.verified && !ver) patchVerified(m.seat);  // 인증 사실을 문서에 남김 (마스터 재부팅 대비)

      if (!m.verified && m.resAt && now - m.resAt > VERIFY_LIMIT && m.online && m.known) {
        // 5분 안에 인증하지 않음 → 자동 퇴실
        if (clearReservation(m.seat)) {
          Serial.printf("%s 인증 시간 초과, 예약 취소\n", m.seat.c_str());
          m.resUid = "";
          m.resAt = 0;
        }
      } else if (m.verified && m.state == ST_FREE && !m.present && millis() - m.verifiedAt > VERIFY_GRACE) {
        // 인증 후 자리를 완전히 떠남 → 사용 종료
        if (clearReservation(m.seat)) {
          Serial.printf("%s 사용 종료\n", m.seat.c_str());
          m.resUid = "";
          m.resAt = 0;
          m.verified = false;
        }
      }
    }
    refresh(m);
  }
}

// ---------- Firebase: 관리자 지시 읽기 (config/control) ----------
void pollControl() {
  String out;
  int code = request("GET", DOCS + "config/control", "", out);
  if (code == 404) return;
  if (code != 200) {
    Serial.printf("지시 읽기 실패 %d\n", code);
    return;
  }
  JsonDocument d;
  if (deserializeJson(d, out)) return;
  JsonObject assign = d["fields"]["assign"]["mapValue"]["fields"];
  JsonObject cmds = d["fields"]["cmds"]["mapValue"]["fields"];

  for (auto &m : mods) {
    if (!m.used) continue;
    String seat = assign[m.id]["stringValue"] | "";
    if (seat != m.seat) {
      m.seat = seat;
      m.resUid = "";  // 좌석이 바뀌면 예약 정보는 다시 읽는다
      m.resAt = 0;
      m.verified = false;
      refresh(m);
      Serial.printf("%s → 좌석 '%s'\n", m.id.c_str(), seat.c_str());
    }
    JsonObject c = cmds[m.id]["mapValue"]["fields"];
    if (c.isNull()) continue;
    long seq = atol(c["seq"]["integerValue"] | "0");  // seq는 초 단위 에포크여야 함
    if (seq <= m.ack) continue;
    String action = c["action"]["stringValue"] | "";
    m.ack = seq;
    dirty = true;
    if (seq < bootEpoch) continue;  // 켜지기 전 명령은 처리한 셈 치고 넘어감
    Serial.printf("명령: %s → %s\n", action.c_str(), m.id.c_str());
    if (action == "reset") {
      sendTo(m.mac, MSG_RESET);
      if (clearReservation(m.seat)) {
        m.resUid = "";
        m.resAt = 0;
        m.verified = false;
      }
      refresh(m);
    } else if (action == "recalibrate") sendTo(m.mac, MSG_CALIBRATE);
    else if (action == "forget") forget(m);
  }
}

// ---------- Firebase: 상태 올리기 (live/status) ----------
String strField(const String &v) { return "{\"stringValue\":\"" + v + "\"}"; }
String intField(long v) { return "{\"integerValue\":\"" + String(v) + "\"}"; }
String boolField(bool v) { return String("{\"booleanValue\":") + (v ? "true" : "false") + "}"; }
String timeField(const String &v) { return "{\"timestampValue\":\"" + v + "\"}"; }

// 모듈이 몇 대든 문서 하나로 묶어 올린다 (쓰기 횟수를 아끼는 핵심)
void upload() {
  String seats, modules;
  for (auto &m : mods) {
    if (!m.used) continue;
    if (modules.length()) modules += ",";
    modules += "\"" + m.id + "\":{\"mapValue\":{\"fields\":{\"online\":" + boolField(m.online) + ",\"ack\":" + intField(m.ack) + "}}}";
    if (!m.seat.length()) continue;  // 할당 안 된 모듈은 좌석에 안 올림
    if (seats.length()) seats += ",";
    seats += "\"" + m.seat + "\":{\"mapValue\":{\"fields\":{\"state\":" + strField(STATE_NAME[m.shown < 7 ? m.shown : LED_UNKNOWN]) +
             ",\"distance\":" + intField(m.distance) + ",\"since\":" + timeField(m.since) +
             ",\"module\":" + strField(m.id) + ",\"reserved\":" + boolField(m.resUid.length() > 0) +
             ",\"verified\":" + boolField(m.verified) + "}}}";
  }
  String body = "{\"fields\":{\"updatedAt\":" + timeField(nowIso()) +
                ",\"seats\":{\"mapValue\":{\"fields\":{" + seats + "}}}" +
                ",\"modules\":{\"mapValue\":{\"fields\":{" + modules + "}}}}}";
  String out;
  int code = request("PATCH", DOCS + "live/status", body, out);
  Serial.printf("상태 올림 → %d\n", code);
  if (code == 200) dirty = false;
}

// ---------- 시작 ----------
void setup() {
  Serial.begin(115200);
  delay(1000);
  rxQueue = xQueueCreate(32, sizeof(Rx));

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);  // 슈퍼미니 보드용. ESP32 Dev Module은 이 줄을 지워도 된다
  while (WiFi.status() != WL_CONNECTED) delay(200);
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
  static unsigned long lastPoll = 0, lastResPoll = 0, lastUpload = 0;

  Rx r;
  while (xQueueReceive(rxQueue, &r, 0)) handleRx(r);

  for (auto &m : mods) {
    if (!m.used) continue;
    if (m.online && millis() - m.lastHeard > OFFLINE_AFTER) m.online = false;  // 소식이 끊긴 모듈
    refresh(m);                    // 시간이 지나 바뀌는 상태(장기 부재 등)도 여기서 반영
    if (m.online) syncLed(m);
  }

  if (WiFi.status() != WL_CONNECTED) {  // 핫스팟이 끊기면 다시 접속
    WiFi.reconnect();
    delay(1000);
    return;
  }
  if (!token.length() || millis() - tokenAt > 50UL * 60 * 1000) {
    if (!signIn()) {
      delay(5000);
      return;
    }
  }
  if (millis() - lastPoll > POLL_EVERY) {
    lastPoll = millis();
    pollControl();
  }
  if (millis() - lastResPoll > RES_POLL_EVERY) {
    lastResPoll = millis();
    pollReservations();
  }
  unsigned long since = millis() - lastUpload;
  if ((dirty && since > UPLOAD_GAP) || since > UPLOAD_EVERY) {
    lastUpload = millis();
    upload();
  }
  delay(10);
}
