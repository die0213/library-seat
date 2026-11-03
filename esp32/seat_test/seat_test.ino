// Firestore 연결 테스트: 센서 없이 가짜 상태를 올리고, 관리자 명령을 받아 출력한다
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <time.h>
#include "secrets.h"

const char *API_KEY = "AIzaSyCgZrG42xqQfCFtZ4oWbaqbPF6JUMUfTBs";  // 웹 API 키 (공개돼도 되는 값)
const String DOC = "https://firestore.googleapis.com/v1/projects/library-seat-6bcba/databases/(default)/documents/";
String SEAT;  // 맡은 좌석: 관리자 화면에서 할당 (비어 있으면 대기)
const char *STATES[] = {"빈자리", "사용중", "잠시비움"};

String token;  // Firebase 출입증 (1시간 유효)
String uid;    // 이 모듈 계정의 UID (modules/{uid})
unsigned long tokenAt = 0;

// 응답 JSON에서 "key": "값" 하나 꺼내기 (라이브러리 없이)
String jsonStr(const String &s, const char *key) {
  int k = s.indexOf(String("\"") + key + "\"");
  if (k < 0) return "";
  int a = s.indexOf('"', s.indexOf(':', k) + 1);
  return s.substring(a + 1, s.indexOf('"', a + 1));
}

// HTTPS 요청 하나. 인증서 검사는 생략(setInsecure)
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
  int code = request("POST", String("https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key=") + API_KEY,
                     String("{\"email\":\"") + MODULE_EMAIL + "\",\"password\":\"" + MODULE_PASS + "\",\"returnSecureToken\":true}", out);
  if (code != 200) {
    Serial.printf("Firebase 로그인 실패 %d: %s\n", code, jsonStr(out, "message").c_str());
    return false;
  }
  token = jsonStr(out, "idToken");
  uid = jsonStr(out, "localId");
  tokenAt = millis();
  Serial.println("Firebase 로그인 성공");
  return true;
}

String nowIso() {
  time_t t = time(nullptr);
  char b[25];
  strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%SZ", gmtime(&t));
  return b;
}

String lastState, since;  // 마지막으로 올린 상태와 그 상태가 시작된 시각

// Firestore 문서에서 필드 하나의 문자열 값 꺼내기 (없거나 null이면 "")
String fieldStr(const String &s, const char *field) {
  int k = s.indexOf(String("\"") + field + "\"");
  if (k < 0) return "";
  String obj = s.substring(k, s.indexOf('}', k));
  return obj.indexOf("stringValue") < 0 ? "" : jsonStr(obj, "stringValue");
}

// 모듈 등록·생존 신호(modules/{uid})를 남기고, 관리자가 할당한 좌석을 읽는다
void checkIn() {
  String out;
  String body = String("{\"fields\":{\"email\":{\"stringValue\":\"") + MODULE_EMAIL +
                "\"},\"lastSeen\":{\"timestampValue\":\"" + nowIso() + "\"}}}";
  // updateMask: email·lastSeen만 고친다 (관리자가 정한 seat는 그대로)
  int code = request("PATCH", DOC + "modules/" + uid +
                     "?updateMask.fieldPaths=email&updateMask.fieldPaths=lastSeen", body, out);
  if (code != 200) {
    Serial.printf("모듈 등록 실패 %d: %s\n", code, jsonStr(out, "message").c_str());
    return;
  }
  String seat = fieldStr(out, "seat");
  if (seat != SEAT) {
    SEAT = seat;
    lastState = "";  // 좌석이 바뀌면 상태 시작 시각도 새로
    Serial.println(SEAT.length() ? ">>> 할당된 좌석: " + SEAT
                                 : ">>> 할당된 좌석 없음 - 관리자 화면 '모듈 관리'에서 좌석을 고르세요");
  }
}

// seats/{좌석} 문서 덮어쓰기 → 웹 카드가 바로 바뀐다
// since: 지금 상태가 시작된 시각(웹의 "n분째"), rssi: 와이파이 세기
void putSeat(const char *state, int dist) {
  if (lastState != state) { lastState = state; since = nowIso(); }
  String body = String("{\"fields\":{\"state\":{\"stringValue\":\"") + state +
                "\"},\"distance\":{\"integerValue\":\"" + dist +
                "\"},\"rssi\":{\"integerValue\":\"" + WiFi.RSSI() +
                "\"},\"since\":{\"timestampValue\":\"" + since +
                "\"},\"updatedAt\":{\"timestampValue\":\"" + nowIso() + "\"}}}";
  String out;
  int code = request("PATCH", DOC + "seats/" + SEAT, body, out);
  Serial.printf("상태 올림: %s → %d\n", state, code);
  if (code != 200) Serial.println(jsonStr(out, "message"));
}

// commands/{좌석}에 관리자 명령이 있으면 출력하고 지운다
void checkCommand() {
  String out;
  int code = request("GET", DOC + "commands/" + SEAT, "", out);
  if (code == 404) return;  // 명령 없음
  if (code != 200) {
    Serial.printf("명령 확인 실패 %d\n", code);
    return;
  }
  String action = jsonStr(out, "stringValue");
  Serial.printf(">>> 관리자 명령 받음: %s\n", action.c_str());
  if (action == "reset") putSeat("빈자리", 0);  // 강제 퇴실: 바로 빈자리로
  request("DELETE", DOC + "commands/" + SEAT, "", out);
}

void setup() {
  Serial.begin(115200);
  while (!Serial) delay(10);
  delay(500);
  if (!strlen(MODULE_PASS)) {
    Serial.println("secrets.h의 MODULE_PASS가 비어 있음");
    while (true) delay(1000);
  }
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);  // 슈퍼미니: 15dBm 이상이면 연결 실패
  while (WiFi.status() != WL_CONNECTED) delay(200);
  Serial.printf("와이파이 연결: %d dBm\n", WiFi.RSSI());

  configTime(0, 0, "pool.ntp.org");  // 업데이트 시각용 인터넷 시계
  while (time(nullptr) < 1700000000) delay(200);
  if (signIn()) checkIn();
}

void loop() {
  static unsigned long lastPut = 0, lastCmd = 0, lastIn = 0;
  static int i = 0;
  if (!token.length() || millis() - tokenAt > 50UL * 60 * 1000) {  // 출입증 없거나 만료 전 재발급
    if (!signIn()) return delay(5000);
  }
  if (millis() - lastIn > 30000) {  // 30초마다 생존 신호 + 할당 확인
    lastIn = millis();
    checkIn();
  }
  if (!SEAT.length()) return;  // 아직 좌석이 없으면 대기
  if (millis() - lastPut > 10000) {
    lastPut = millis();
    putSeat(STATES[i++ % 3], 40 + i % 30);
  }
  if (millis() - lastCmd > 3000) {
    lastCmd = millis();
    checkCommand();
  }
}
