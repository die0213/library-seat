// 좌석 모듈: 센서로 자리 상태를 판단해 ESP-NOW로 마스터에 보낸다
// 모든 모듈에 같은 코드를 올린다. 좌석 번호는 웹에서 정한다
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <Adafruit_NeoPixel.h>
#include "protocol.h"

// 핀 번호: 슬레이브 회로도 기준
const int PIN_TRIG = 6, PIN_ECHO = 5, PIN_PIR = 0, PIN_PIXEL = 8;

const int NUM_PIXELS = 8;      // 네오픽셀 개수 (실제보다 많아도 괜찮음)
const int PIXEL_BRIGHT = 10;   // 밝기 0~255: 켜진 것만 보이게 아주 약하게
Adafruit_NeoPixel pixels(NUM_PIXELS, PIN_PIXEL, NEO_GRB + NEO_KHZ800);

// 판단 기준: 실제 센서로 시험하며 고치기
const int DIFF_CM = 15;                   // 기준 거리와 이만큼 다르면 물체가 있다고 봄
const unsigned long MOTION_HOLD = 60000;  // 움직임 후 이 시간까지는 사람이 있다고 봄
const unsigned long SEND_EVERY = 5000;    // 상태가 안 바뀌어도 보내는 간격(생존 신호)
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
SeatState judge(int dist) {
  if (digitalRead(PIN_PIR) == HIGH) {
    lastMotion = millis();
    forcedFree = false;
  }
  if (forcedFree) return ST_FREE;
  bool object = dist > 0 && abs(dist - baseline) > DIFF_CM;
  bool moving = lastMotion && millis() - lastMotion < MOTION_HOLD;
  if (moving) return ST_BUSY;             // 움직임이 있으면 사람이 있음
  return object ? ST_AWAY : ST_FREE;      // 물체만 있으면 자리 비움, 없으면 빈자리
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
  Msg hello = {PROTO_VER, MSG_HELLO, 0, 0};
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
  pinMode(PIN_PIR, INPUT);

  // 켜지면 네오픽셀을 약한 흰빛으로 켜 둔다
  pixels.begin();
  pixels.setBrightness(PIXEL_BRIGHT);
  pixels.fill(pixels.Color(255, 255, 255));
  pixels.show();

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

  int dist = readDistance();
  SeatState st = judge(dist);
  if (st != lastState || millis() - lastSend > SEND_EVERY) {
    Msg m = {PROTO_VER, MSG_STATUS, (uint8_t)st, (uint16_t)dist};
    esp_now_send(masterMac, (const uint8_t *)&m, sizeof m);
    lastState = st;
    lastSend = millis();
  }
  delay(200);
}
