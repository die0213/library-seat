// 모듈과 마스터가 주고받는 메시지 형식. master/protocol.h와 모듈 쪽 protocol.h는 항상 똑같아야 한다
#pragma once
#include <stdint.h>

const uint8_t PROTO_VER = 2;  // 형식을 바꾸면 올린다 (버전이 다른 보드의 메시지는 무시됨)

enum MsgType : uint8_t {
  MSG_HELLO = 1,  // 모듈 → 전체: 마스터 있어요? (켜질 때)
  MSG_HERE,       // 마스터 → 모듈: 여기 있어
  MSG_STATUS,     // 모듈 → 마스터: 지금 상태 (state, distance, present)
  MSG_RESET,      // 마스터 → 모듈: 강제 퇴실
  MSG_CALIBRATE,  // 마스터 → 모듈: 재보정
  MSG_FORGET,     // 마스터 → 모듈: 연결 해제됨, 리셋할 때까지 대기
  MSG_LED,        // 마스터 → 모듈: 이 색으로 NeoPixel을 켜라 (led, r, g, b)
  MSG_VERIFY,     // 모듈 → 마스터: 본인 인증 버튼 눌림
};

// 모듈이 센서로 판단하는 상태
enum SeatState : uint8_t { ST_FREE = 0, ST_BUSY, ST_AWAY };

// 마스터가 예약 정보까지 합쳐 최종 결정하는 표시 상태 (앞 3개는 SeatState와 값이 같다)
enum LedMode : uint8_t {
  LED_FREE = 0,  // 빈 자리
  LED_BUSY,      // 사용중
  LED_AWAY,      // 자리비움
  LED_WAIT,      // 예약·인증 대기
  LED_ALERT,     // 미예약자 부정 사용중
  LED_LONG,      // 장기 부재
  LED_UNKNOWN,   // 미확인 (연결 끊김 / 좌석 미할당)
};

struct __attribute__((packed)) Msg {
  uint8_t ver;        // PROTO_VER
  uint8_t type;       // MsgType
  uint8_t state;      // SeatState (MSG_STATUS일 때)
  uint16_t distance;  // cm (MSG_STATUS일 때)
  uint8_t present;    // 1 = 자리에 뭔가 있음. 빈자리 상태에서도 측정 (MSG_STATUS일 때)
  uint8_t led;        // LedMode (MSG_LED일 때)
  uint8_t r, g, b;    // 색 (MSG_LED일 때)
};
