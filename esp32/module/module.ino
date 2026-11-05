// 좌석 모듈: 센서로 자리 상태를 판단해 ESP-NOW로 마스터에 보낸다
// 모든 모듈에 같은 코드를 올린다. 좌석 번호는 웹에서 정한다
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <Adafruit_NeoPixel.h>
#include <Preferences.h>
#include "protocol.h"

// 핀 번호: 슬레이브 회로도 기준
const int PIN_TRIG = 6, PIN_ECHO = 5, PIN_PIR = 0, PIN_PIXEL = 8;

const int NUM_PIXELS = 12;  // 네오픽셀 12구
Adafruit_NeoPixel pixels(NUM_PIXELS, PIN_PIXEL, NEO_GRB + NEO_KHZ800);

// 좌석 상태별 색: 빈자리 초록, 사용중 빨강, 자리비움 노랑 (주황은 약한 밝기에서 빨강과 구분이 안 됨)
const uint32_t STATE_COLOR[] = {0x00FF00, 0xFF0000, 0xFFE000};
const uint32_t COLOR_IDLE = 0xFFFFFF;  // 켜진 직후·마스터 찾는 중: 흰색
uint32_t pixColor = COLOR_IDLE;

// 판단 기준·밝기: 관리자 화면에서 바꾸면 플래시에 저장 (괄호 안은 처음 값)
Preferences prefs;
uint16_t cfgDiff = 15;  // 기준 거리와 이만큼(cm) 다르면 물체가 있다고 봄
uint16_t cfgHold = 60;  // 움직임 후 이 시간(초)까지는 사람이 있다고 봄
uint8_t cfgBright = 10; // 네오픽셀 밝기 0~255 (켜진 것만 보이게 약하게)
volatile bool wantConfig = false;
Msg newCfg;  // 마스터가 보낸 설정 (loop에서 적용)

const unsigned long SEND_EVERY = 1000;  // 상태가 안 바뀌어도 보내는 간격 (상세 창 갱신용)
const int MAX_FAILS = 5;                  // 연속 전송 실패가 이만큼이면 마스터를 다시 찾음

const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

enum LinkMode { SEARCHING, LINKED, FORGOTTEN };
volatile LinkMode linkMode = SEARCHING;
uint8_t masterMac[6];
volatile uint8_t masterCh = 0;  // 마스터 응답이 실제로 들어온 채널
volatile bool gotHere = false, wantReset = false, wantCalibrate = false;
volatile int fails = 0;

int baseline = 0;         // 빈 자리일 때의 거리(cm)
bool forcedFree = false;  // 강제 퇴실 후: 다음 움직임까지 빈자리 유지
unsigned long lastMotion = 0;
int lockState = -1;                       // 관리자가 고정한 상태 (-1 = 센서로 자동 판정)
volatile uint8_t newLock = FORCE_AUTO;    // 마스터가 보낸 고정 명령 (loop에서 적용)
volatile bool wantLock = false;

// ---------- 센서 ----------
int readDistance() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  unsigned long us = pulseIn(PIN_ECHO, HIGH, 30000);  // 30ms 안에 없으면 0
  return us ? us / 58 : 0;
}

// 빈 자리일 때 여러 번 재서 평균을 기준값으로 저장
void calibrate() {
  long sum = 0;
  int n = 0;
  for (int i = 0; i < 10; i++) {
    int d = readDistance();
    if (d > 0) {
      sum += d;
      n++;
    }
    delay(100);
  }
  if (n) baseline = sum / n;
  Serial.printf("보정 완료: 기준 %d cm\n", baseline);
}

// ---------- 판단 ----------
const unsigned long PIR_CONFIRM = 1000;  // PIR이 이 시간(ms) 넘게 계속 켜져 있어야 움직임으로 인정 (순간 잡음 거르기)
unsigned long pirSince = 0;              // PIR이 켜지기 시작한 시각 (0 = 꺼져 있음)

SeatState judge(int dist) {
  if (digitalRead(PIN_PIR) == HIGH) {
    if (!pirSince) pirSince = millis();
    if (millis() - pirSince >= PIR_CONFIRM) {
      lastMotion = millis();
      forcedFree = false;
    }
  } else {
    pirSince = 0;
  }
  if (lockState >= 0) return (SeatState)lockState;  // 관리자가 고정하면 센서 무시
  if (forcedFree) return ST_FREE;
  bool object = dist > 0 && abs(dist - baseline) > cfgDiff;
  bool moving = lastMotion && millis() - lastMotion < cfgHold * 1000UL;
  if (moving) return ST_BUSY;             // 움직임이 있으면 사람이 있음
  return object ? ST_AWAY : ST_FREE;      // 물체만 있으면 자리 비움, 없으면 빈자리
}

// ---------- 설정 ----------
void showPixels() {
  pixels.setBrightness(cfgBright);
  pixels.fill(pixColor);
  pixels.show();
}

// 색이 바뀔 때만 다시 켠다
void setColor(uint32_t c) {
  if (c == pixColor) return;
  pixColor = c;
  showPixels();
}

// 마스터가 보낸 설정을 범위 안으로 맞춰 적용하고 플래시에 저장
void applyConfig(const Msg &c) {
  cfgDiff = constrain(c.diffCm, 3, 200);
  cfgHold = constrain(c.holdSec, 5, 600);
  cfgBright = c.bright;
  prefs.putUShort("diff", cfgDiff);
  prefs.putUShort("hold", cfgHold);
  prefs.putUChar("bright", cfgBright);
  showPixels();
  Serial.printf("설정 변경: 거리 차이 %d cm, 움직임 유지 %d초, 밝기 %d\n", cfgDiff, cfgHold, cfgBright);
}

// ---------- 통신 ----------
void onRecv(const esp_now_recv_info *info, const uint8_t *data, int len) {
  const uint8_t *mac = info->src_addr;
  if (len != sizeof(Msg)) return;
  const Msg *m = (const Msg *)data;
  if (m->ver != PROTO_VER) return;
  switch (m->type) {
    case MSG_HERE:
      memcpy(masterMac, mac, 6);
      // 마스터가 알려 준 채널을 쓴다 (수신 채널은 인접 채널과 겹쳐 틀릴 수 있음)
      masterCh = m->state ? m->state : info->rx_ctrl->channel;
      gotHere = true;
      break;
    case MSG_RESET: wantReset = true; break;
    case MSG_CALIBRATE: wantCalibrate = true; break;
    case MSG_FORGET: linkMode = FORGOTTEN; break;
    case MSG_CONFIG:
      newCfg = *m;
      wantConfig = true;
      break;
    case MSG_FORCE:
      newLock = m->state;
      wantLock = true;
      break;
  }
}

void onSent(const wifi_tx_info_t *info, esp_now_send_status_t st) {
  if (linkMode != LINKED) return;
  fails = st == ESP_NOW_SEND_SUCCESS ? 0 : fails + 1;
}

void addPeer(const uint8_t *mac) {
  if (esp_now_is_peer_exist(mac)) esp_now_del_peer(mac);
  esp_now_peer_info_t p = {};
  memcpy(p.peer_addr, mac, 6);
  p.channel = 0;  // 0 = 지금 채널 사용
  esp_now_add_peer(&p);
}

// 채널 1~13을 돌며 마스터를 찾는다
void searchMaster() {
  Msg hello = {PROTO_VER, MSG_HELLO};  // 나머지 칸은 0
  gotHere = false;
  while (!gotHere) {
    for (int ch = 1; ch <= 13 && !gotHere; ch++) {
      esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
      addPeer(BROADCAST);
      esp_now_send(BROADCAST, (const uint8_t *)&hello, sizeof hello);
      delay(150);
      if (gotHere) {
        esp_wifi_set_channel(masterCh, WIFI_SECOND_CHAN_NONE);  // 마스터 채널로 고정
        addPeer(masterMac);
        fails = 0;
        linkMode = LINKED;
        Serial.printf("마스터 찾음: 채널 %d\n", masterCh);
      }
    }
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_PIR, INPUT_PULLDOWN);  // PIR 선이 빠져 있으면 '움직임 없음'으로 읽히게

  // 저장된 설정 불러오기 (처음이면 위의 기본값)
  prefs.begin("seat");
  cfgDiff = prefs.getUShort("diff", cfgDiff);
  cfgHold = prefs.getUShort("hold", cfgHold);
  cfgBright = prefs.getUChar("bright", cfgBright);

  // 켜지면 네오픽셀을 약한 흰빛으로 켜 둔다
  pixels.begin();
  showPixels();

  WiFi.mode(WIFI_STA);  // ESP-NOW만 쓰므로 공유기에는 접속하지 않음
  WiFi.disconnect();
  WiFi.setTxPower(WIFI_POWER_8_5dBm);  // 슈퍼미니: 출력이 크면 전송 실패 (마스터와 같은 값)
  esp_now_init();
  esp_now_register_recv_cb(onRecv);
  esp_now_register_send_cb(onSent);
  Serial.printf("내 MAC: %s\n", WiFi.macAddress().c_str());

  calibrate();
  searchMaster();
}

void loop() {
  static unsigned long lastSend = 0;
  static int lastState = -1;

  if (linkMode == FORGOTTEN) {  // 연결 해제됨: 리셋 버튼을 누를 때까지 대기
    delay(1000);
    return;
  }
  if (fails >= MAX_FAILS) {  // 핫스팟 채널이 바뀌었거나 마스터가 꺼짐
    Serial.println("마스터를 다시 찾는 중");
    setColor(COLOR_IDLE);
    linkMode = SEARCHING;
    searchMaster();
  }
  if (wantCalibrate) {
    wantCalibrate = false;
    calibrate();
  }
  if (wantReset) {
    wantReset = false;
    forcedFree = true;
    lastMotion = 0;
  }
  if (wantConfig) {
    wantConfig = false;
    applyConfig(newCfg);
    lastState = -1;  // 바뀐 설정을 바로 보고
  }
  if (wantLock) {
    wantLock = false;
    lockState = newLock <= ST_AWAY ? newLock : -1;
    forcedFree = false;
    Serial.printf(lockState < 0 ? "상태 고정 해제: 자동 판정\n" : "상태 고정: %d\n", lockState);
  }

  int dist = readDistance();
  SeatState st = judge(dist);
  setColor(STATE_COLOR[st]);
  if (st != lastState || millis() - lastSend > SEND_EVERY) {
    Msg m = {PROTO_VER, MSG_STATUS, (uint8_t)st};
    m.distance = dist;
    m.baseline = baseline;
    m.flags = (digitalRead(PIN_PIR) == HIGH ? FL_PIR : 0) | (forcedFree ? FL_FORCED : 0) | (lockState >= 0 ? FL_LOCKED : 0);
    m.motionAgo = lastMotion ? min((millis() - lastMotion) / 1000, 65534UL) : NO_MOTION;
    m.uptime = millis() / 1000;
    m.diffCm = cfgDiff;
    m.holdSec = cfgHold;
    m.bright = cfgBright;
    esp_now_send(masterMac, (const uint8_t *)&m, sizeof m);
    lastState = st;
    lastSend = millis();
  }
  delay(200);
}
