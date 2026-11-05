// 세 화면이 같이 쓰는 값과 함수
export const DOMAIN = "@library-seat.com"; // 아이디만 치면 붙는 도메인
export const ADMIN = "admin" + DOMAIN; // firestore.rules의 관리자 이메일과 같아야 함

export const $ = (id) => document.getElementById(id);

// 마스터가 올리는 live/status 문서 → 좌석 목록 [{ id, state, distance, since, module, updatedAt }]
// 좌석마다 시각이 따로 없으므로 문서 전체의 updatedAt(마지막 업로드)을 붙인다
export const liveSeats = (data) =>
  Object.entries(data?.seats ?? {}).map(([id, v]) => ({
    id,
    ...v,
    updatedAt: data.updatedAt,
  }));

// 좌석 상태 → 카드 색 (마스터가 올리는 state 값 기준)
const KIND = {
  빈자리: "free",
  사용중: "busy",
  자리비움: "away",
  잠시비움: "away",
  장기부재: "away",
};
export const LABEL = {
  free: "빈자리",
  busy: "사용 중",
  away: "자리 비움",
  off: "확인 안 됨",
};

// 좌석 위치 이름(places 컬렉션, 관리자 화면에서 고침). 없으면 "위치 미정"
export const placeOf = (places, id) => places[id] || "위치 미정";

const ms = (t) => t?.toMillis?.() ?? t;

// 마지막 신호가 2분 넘게 없으면 연결 끊김
export function kindOf(s) {
  const t = ms(s.updatedAt);
  if (t && Date.now() - t > 120000) return "off";
  return KIND[s.state] ?? "off";
}

// 분 → "1시간 12분"
const span = (m) =>
  m < 60
    ? `${m}분`
    : `${Math.floor(m / 60)}시간${m % 60 ? ` ${m % 60}분` : ""}`;

// 마지막 신호 시각 → "방금" / "3분 전"
export function seen(s) {
  const t = ms(s.updatedAt);
  if (!t) return "기록 없음";
  const m = Math.floor((Date.now() - t) / 60000);
  return m < 1 ? "방금" : `${span(m)} 전`;
}

// 카드 아래 시간: 모듈이 since(상태 시작 시각)를 보내면 "n분째", 없으면 마지막으로 확인한 시각
export function ago(s) {
  if (s.kind === "off") return "지금 상태를 알 수 없어요";
  const since = ms(s.since);
  if (!since) return seen(s) === "방금" ? "방금 확인" : `${seen(s)} 확인`;
  const m = Math.floor((Date.now() - since) / 60000);
  if (m < 1) return s.kind === "free" ? "방금 비었어요" : "방금 시작";
  return s.kind === "away" ? `${span(m)}째 비움` : `${span(m)}째`;
}

// 좌석 목록에 kind를 붙이고 번호순 정렬
export const withKind = (seats) =>
  seats
    .map((s) => ({ ...s, kind: kindOf(s) }))
    .sort((a, b) => a.id.localeCompare(b.id, "ko", { numeric: true }));

// 화면에 넣기 전에 HTML 특수문자를 바꾼다 (회원이 이름에 태그를 넣어도 실행되지 않게)
export const esc = (v) =>
  String(v ?? "").replace(/[&<>"']/g, (c) => `&#${c.charCodeAt(0)};`);

// 자리 비움이 longMin분을 넘으면 장기 부재 (관리자 화면에서 바꾸면 settings/public.longMin)
export let longMin = 30;
export const setLongMin = (v) => (longMin = Number(v) > 0 ? Number(v) : 30);
export const isLong = (s) =>
  s.kind === "away" &&
  (s.state === "장기부재" ||
    Date.now() - (ms(s.since) ?? Date.now()) > longMin * 60000);

// 아이디로 가입한 계정(가짜 도메인)은 메일을 받을 수 없음
export const realMail = (email) => !!email && !email.endsWith(DOMAIN);
