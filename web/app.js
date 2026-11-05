// 좌석 보기 화면: 로그인 없이 누구나 본다
import { auth, db } from "./firebase.js";
import {
  signOut,
  onAuthStateChanged,
} from "https://www.gstatic.com/firebasejs/11.0.2/firebase-auth.js";
import {
  collection,
  doc,
  onSnapshot,
} from "https://www.gstatic.com/firebasejs/11.0.2/firebase-firestore.js";
import {
  $,
  liveSeats,
  ADMIN,
  LABEL,
  placeOf,
  ago,
  withKind,
  esc,
  isLong,
  longMin,
  setLongMin,
} from "./seat.js";
import { checkIn } from "./account.js";

// 상단: 로그인 전엔 로그인 버튼, 후엔 이름·내 설정·로그아웃 (관리자는 관리자 화면 링크)
onAuthStateChanged(auth, async (user) => {
  $("me").hidden = !user;
  $("to-login").hidden = !!user;
  $("who").textContent = user ? user.displayName || user.email : "";
  $("role").hidden = user?.email !== ADMIN;
  // 이미 로그인된 채로 들어와도 정지 여부를 확인한다
  if (user && !(await checkIn(user).catch(() => true)))
    alert("관리자가 이용을 정지한 계정이라 로그아웃했어요.");
});
$("logout").onclick = () => signOut(auth);

let seats = [];
let places = {}; // 좌석 → 위치 이름
let filter = "all";
let loaded = false; // 첫 데이터가 오기 전엔 숫자 대신 – 를 그대로 둔다
let offline = false; // 내 인터넷이 끊겨 저장된 옛 정보를 보는 중

// 상태 글자: 30분 넘게 비우면 "장기 부재"
const stateText = (s) => (isLong(s) ? "장기 부재" : LABEL[s.kind]);

function render() {
  if (!loaded) return;
  // 관리자가 등록만 하고 아직 모듈 신호가 없는 좌석도 "확인 안 됨"으로 보여 준다
  const list = withKind([
    ...seats,
    ...Object.keys(places)
      .filter((id) => !seats.some((s) => s.id === id))
      .map((id) => ({ id })),
  ]);
  for (const k of ["free", "busy", "away"])
    $(`n-${k}`).textContent = list.filter((s) => s.kind === k).length;
  $("h-free").textContent = $("n-free").textContent;
  // 요약 아래: 전체 좌석과 상태를 모르는 좌석까지 적어 숫자 합이 맞게
  const off = list.filter((s) => s.kind === "off").length;
  $("h-sub").textContent = list.length
    ? `전체 ${list.length}석${off ? ` · 상태 확인 안 됨 ${off}석` : ""}`
    : "아직 등록된 좌석이 없어요";

  // 실시간 배지: 내 인터넷 끊김 > 확인되는 좌석 없음 > 정상
  const [cls, txt] = offline
    ? ["down", "인터넷 끊김 · 예전 정보예요"]
    : list.length && off === list.length
      ? ["stale", "좌석 상태를 확인할 수 없어요"]
      : ["", "실시간 · 바로 반영"];
  $("live").className = "live " + cls;
  $("live-t").textContent = txt;

  // 자리 비움 목록: 오래 비운 자리부터
  const away = list
    .filter((s) => s.kind === "away")
    .sort((a, b) => isLong(b) - isLong(a));
  $("away-n").textContent = `${away.length}석`;
  $("away-list").innerHTML = away.length
    ? away
        .map(
          (s) =>
            `<li class="${isLong(s) ? "long" : ""}"><b>${esc(s.id)}</b><div><strong>${esc(s.id)} · ${esc(placeOf(places, s.id))}</strong>${stateText(s)} · ${ago(s)}</div></li>`,
        )
        .join("")
    : `<li>지금 비운 자리가 없어요</li>`;

  const shown = filter === "all" ? list : list.filter((s) => s.kind === filter);
  $("seats").innerHTML = shown.length
    ? shown
        .map(
          (s) => `<li class="seat ${s.kind}${isLong(s) ? " long" : ""}">
            <div class="id">${esc(s.id)}</div>
            <div class="place">${esc(placeOf(places, s.id))}</div>
            <span class="state">${stateText(s)}</span>
            <div class="time">${ago(s)}</div>
          </li>`,
        )
        .join("")
    : `<li class="empty">${list.length ? "해당하는 자리가 없어요" : "아직 등록된 좌석이 없어요"}</li>`;
}

// 필터 칩
const filterBtns = document.querySelectorAll("[data-f]");
filterBtns.forEach((c) => {
  c.onclick = () => {
    filter = c.dataset.f;
    filterBtns.forEach((x) => x.classList.toggle("on", x.dataset.f === filter));
    render();
  };
});

// 좌석 상태 실시간 표시 (마스터가 올리는 live/status). 실패하면 "불러오는 중"에 멈추지 않고 이유를 보여 준다
onSnapshot(
  doc(db, "live", "status"),
  { includeMetadataChanges: true }, // 서버 연결이 끊겼는지(fromCache)도 받기
  (snap) => {
    offline = snap.metadata.fromCache;
    // 처음 연결 때 캐시만 있는 상태는 건너뛰고 서버 응답을 기다린다
    if (!loaded && offline && navigator.onLine) return;
    loaded = true;
    seats = liveSeats(snap.data());
    render();
  },
  (e) =>
    ($("seats").innerHTML =
      `<li class="empty">좌석 정보를 불러오지 못했어요 (${esc(e.code)})</li>`),
);
// 위치 이름: 관리자가 고치면 바로 반영
onSnapshot(collection(db, "places"), (snap) => {
  places = Object.fromEntries(snap.docs.map((d) => [d.id, d.data().name]));
  render();
});
setInterval(render, 30000); // "n분째"·확인 안 됨·장기 부재 표시 갱신
// 브라우저가 인터넷 끊김을 먼저 알면 바로 배지에 반영
addEventListener("offline", () => ((offline = true), render()));
// 장기 부재 기준 시간: 관리자가 바꾸면 바로 반영
const showLongHint = () =>
  ($("long-hint").textContent =
    `${longMin}분 넘게 비우면 장기 부재로 표시돼요`);
showLongHint();
onSnapshot(doc(db, "settings", "public"), (snap) => {
  setLongMin(snap.data()?.longMin);
  showLongHint();
  render();
});
