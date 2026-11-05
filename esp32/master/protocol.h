// 모듈과 마스터가 주고받는 메시지 형식. master/protocol.h와 항상 똑같아야 한다
#pragma once
#include <stdint.h>

const uint8_t PROTO_VER = 2;  // 형식을 바꾸면 올린다 (2: 상세 값·원격 설정 추가)

enum MsgType : uint8_t {
  MSG_HELLO = 1,  // 모듈 → 전체: 마스터 있어요? (켜질 때)
  MSG_HERE,       // 마스터 → 모듈: 여기 있어
  MSG_STATUS,     // 모듈 → 마스터: 지금 상태
  MSG_RESET,      // 마스터 → 모듈: 강제 퇴실
  MSG_CALIBRATE,  // 마스터 → 모듈: 재보정
  MSG_FORGET,     // 마스터 → 모듈: 연결 해제됨, 리셋할 때까지 대기
  MSG_CONFIG,     // 마스터 → 모듈: 설정 변경 (diffCm·holdSec·bright)
  MSG_FORCE,      // 마스터 → 모듈: 상태 고정 (state = SeatState, FORCE_AUTO = 자동 판정으로)
};

const uint8_t FORCE_AUTO = 0xFF;

enum SeatState : uint8_t { ST_FREE = 0, ST_BUSY, ST_AWAY };

// flags 비트
const uint8_t FL_PIR = 1;     // PIR이 지금 움직임 감지 중
const uint8_t FL_FORCED = 2;  // 강제 퇴실 후 다음 움직임까지 빈자리 유지 중
const uint8_t FL_LOCKED = 4;  // 관리자가 상태를 고정함 (센서 무시)

const uint16_t NO_MOTION = 0xFFFF;  // motionAgo: 켜진 뒤 움직임이 한 번도 없음

struct __attribute__((packed)) Msg {
  uint8_t ver;         // PROTO_VER
  uint8_t type;        // MsgType
  uint8_t state;       // SeatState (MSG_STATUS일 때) / 마스터 와이파이 채널 (MSG_HERE일 때)
  uint16_t distance;   // cm, 0 = 반사파 못 받음 (이하 MSG_STATUS일 때)
  uint16_t baseline;   // 보정한 빈자리 거리 cm
  uint8_t flags;       // FL_PIR | FL_FORCED | FL_LOCKED
  uint16_t motionAgo;  // 마지막 움직임 후 초 (NO_MOTION = 없음)
  uint32_t uptime;     // 켜진 뒤 초
  // 설정: MSG_STATUS에서는 지금 값, MSG_CONFIG에서는 바꿀 값
  uint16_t diffCm;     // 기준 거리와 이만큼 다르면 물체 있음
  uint16_t holdSec;    // 움직임 후 이 시간까지 사용중
  uint8_t bright;      // 네오픽셀 밝기 0~255
};
