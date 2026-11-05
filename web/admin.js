// 관리자 화면: admin 계정만. 좌석 명령, 모듈 상태, 회원 관리
import { auth, db } from "./firebase.js";
import {
  signOut,
  onAuthStateChanged,
  sendPasswordResetEmail,
} from "https://www.gstatic.com/firebasejs/11.0.2/firebase-auth.js";
import {
  collection,
  doc,
  onSnapshot,
  setDoc,
  deleteDoc,
  deleteField,
  writeBatch,
  updateDoc,
} from "https://www.gstatic.com/firebasejs/11.0.2/firebase-firestore.js";
import {
  $,
  liveSeats,
  ADMIN,
  LABEL,
  seen,
  ago,
  withKind,
  esc,
  isLong,
  realMail,
  setLongMin,
  longMin,
} from "./seat.js";

const show = (msg, bad) => {
  $("msg").textContent = msg;
  $("msg").classList.toggle("bad", !!bad);
};
const fail = (e) => show("실패: " + (e.code ?? e.message), true);
const ACT = {
  reset: "강제 퇴실",
  recalibrate: "재보정",
  forget: "연결 해제",
  config: "설정 변경",
  force: "상태 고정",
};
const STATE_LABEL = ["빈자리", "사용중", "자리비움"];

// 관리자 지시 문서: 마스터가 15초마다 읽어서 모듈에 전달
const CONTROL = doc(db, "config", "control");

$("logout").onclick = () =>
  signOut(auth).then(() => (location.href = "index.html"));

// 관리자가 아니면 로그인 화면으로 (실제 권한은 firestore.rules가 UID로 막음)
onAuthStateChanged(auth, (user) => {
  if (user?.email !== ADMIN) return (location.href = "login.html");
  $("who").textContent = user.email;
  $("page").hidden = false;
  watch();
});

let seats = [];
let users = [];
let places = {}; // 좌석 → 위치 이름
let live = {}; // 마스터가 올린 live/status { seats, modules, updatedAt }
let control = {}; // 관리자 지시 config/control { assign: {MAC: 좌석}, cmds: {MAC: {action, seq}} }
let modules = []; // 마스터에 붙은 모듈 { id(MAC), online, ack, seat }

// live·control을 합쳐 모듈 목록을 만든다
function buildModules() {
  const fresh =
    live.updatedAt?.toMillis && Date.now() - live.updatedAt.toMillis() < 120000;
  modules = Object.entries(live.modules ?? {})
    .map(([id, v]) => ({
      id,
      online: fresh && v.online, // 마스터가 2분 넘게 안 올리면 마스터째 끊김
      ack: Number(v.ack ?? 0),
      seat: control.assign?.[id] || null,
    }))
    .sort((a, b) => a.id.localeCompare(b.id));
}

// 좌석 → 아직 마스터가 처리하지 않은 명령 (명령 번호 seq가 모듈의 ack보다 크면 대기 중)
function pendingOf(seat) {
  const m = modules.find((x) => x.seat === seat);
  const c = m && control.cmds?.[m.id];
  return c && Number(c.seq) > m.ack ? c.action : null;
}

// 등록된 좌석 번호 목록 (위치 이름이 있거나 신호를 보낸 적 있는 좌석)
const seatIds = () =>
  [...new Set([...Object.keys(places), ...seats.map((s) => s.id)])].sort(
    (a, b) => a.localeCompare(b, "ko", { numeric: true }),
  );

// 모듈 관리 표: 연결 상태와 맡은 좌석 고르기
function renderModules() {
  if (document.activeElement?.classList.contains("mod-seat")) return;
  const ids = seatIds();
  $("module-rows").innerHTML = modules.length
    ? modules
        .map((m) => {
          const on = m.online;
          const opts = ids
            .map((id) => {
              const other = modules.find((x) => x.seat === id && x.id !== m.id);
              return `<option value="${esc(id)}" ${m.seat === id ? "selected" : ""}>${esc(id)} · ${esc(places[id] || "위치 미정")}${other ? " (다른 모듈 사용 중)" : ""}</option>`;
            })
            .join("");
          return `<tr>
            <td><b>${esc(m.id)}</b></td>
            <td><span class="pill ${on ? "free" : "off"}">${on ? "연결됨" : "연결 끊김"}</span></td>
            <td>${seen(live)}</td>
            <td><select class="mod-seat" data-mod="${esc(m.id)}">
              <option value="" ${m.seat ? "" : "selected"}>할당 안 함</option>${opts}
            </select></td>
            <td>${m.seat ? "" : `<small class="sub">좌석을 고르면 작동해요</small>`}
              <button class="btn" data-detail="${esc(m.id)}">자세히</button>
              <button class="btn" data-forget="${esc(m.id)}" title="모듈은 리셋 버튼을 눌러야 다시 붙어요">연결 해제</button></td>
          </tr>`;
        })
        .join("")
    : `<tr><td colspan="5" class="none">아직 마스터에 붙은 모듈이 없어요. 마스터와 모듈을 켜면 자동으로 나타나요</td></tr>`;
}

function renderSeats() {
  const list = withKind(seats);
  renderModules();
  // 위치 이름을 입력하는 중이면 표를 다시 그리지 않는다 (쓰던 글자가 지워지지 않게)
  if (document.activeElement?.classList.contains("place-in")) return;
  // 아직 신호가 없어도 위치 이름을 미리 정한 좌석은 표에 보여 준다
  const rows = [
    ...list,
    ...Object.keys(places)
      .filter((id) => !seats.some((s) => s.id === id))
      .map((id) => ({ id, kind: "off", none: true })),
  ];
  $("seat-rows").innerHTML = rows.length
    ? rows
        .map((s) => {
          const p = pendingOf(s.id);
          return `<tr>
            <td><b>${esc(s.id)}</b></td>
            <td class="place-cell"><input class="place-in" data-place="${esc(s.id)}" value="${esc(places[s.id])}" maxlength="30" placeholder="예: 2층 창가 1번" /><button class="btn" data-save="${esc(s.id)}">저장</button></td>
            <td>${
              s.none
                ? `<small class="sub">아직 신호 없음</small>`
                : `<span class="pill ${isLong(s) ? "long" : s.kind}">${isLong(s) ? "장기 부재" : LABEL[s.kind]}</span>${s.locked ? ` <span class="pill off" title="관리자가 고정함 (모듈 '자세히'에서 해제)">고정</span>` : ""} <small class="sub">${ago(s)}</small>`
            }</td>
            <td>${s.distance != null ? esc(s.distance) + "cm" : "—"}</td>
            <td>${s.none ? "—" : seen(s)}</td>
            <td>${
              s.none
                ? "—"
                : p
                  ? `<span class="pill away">'${ACT[p] ?? esc(p)}' 대기 중</span>`
                  : `<button class="btn busy" data-cmd="reset" data-seat="${esc(s.id)}">강제 퇴실</button>
                   <button class="btn" data-cmd="recalibrate" data-seat="${esc(s.id)}">재보정</button>`
            } <button class="btn" data-del="${esc(s.id)}" title="좌석 삭제">삭제</button></td>
          </tr>`;
        })
        .join("")
    : `<tr><td colspan="6" class="none">아직 좌석이 없어요. 아래에서 좌석 번호와 위치를 먼저 등록할 수 있어요</td></tr>`;
}

function renderUsers() {
  const list = [...users].sort((a, b) =>
    (a.email ?? "").localeCompare(b.email ?? ""),
  );
  $("user-n").textContent = `가입한 회원 ${list.length}명`;
  const date = (t) =>
    t?.toDate ? `${t.toDate().getMonth() + 1}/${t.toDate().getDate()}` : "—";
  $("user-rows").innerHTML = list.length
    ? list
        .map(
          (u) => `<tr>
            <td>${esc(u.email)}</td>
            <td>${esc(u.name) || "—"}</td>
            <td>${date(u.createdAt)}</td>
            <td>${date(u.lastLogin)}</td>
            <td><span class="pill ${u.banned ? "busy" : "free"}">${u.banned ? "이용 정지" : "정상"}</span></td>
            <td>${
              u.email === ADMIN
                ? `<small class="sub">관리자</small>`
                : `${
                    realMail(u.email)
                      ? `<button class="btn" data-reset="${esc(u.email)}">재설정 메일</button>`
                      : `<small class="sub" title="아이디로 가입한 계정은 메일을 받을 수 없어요">메일 없음</small>`
                  }
                   <button class="btn ${u.banned ? "free" : "busy"}" data-ban="${esc(u.id)}" data-to="${!u.banned}" data-email="${esc(u.email)}">${u.banned ? "정지 해제" : "이용 정지"}</button>`
            }</td>
          </tr>`,
        )
        .join("")
    : `<tr><td colspan="6" class="none">아직 회원 정보가 없어요 (로그인한 적 있는 회원부터 보여요)</td></tr>`;
}

function watch() {
  // 마스터가 올리는 좌석·모듈 상태
  onSnapshot(
    doc(db, "live", "status"),
    (snap) => {
      live = snap.data() ?? {};
      seats = liveSeats(live);
      buildModules();
      renderSeats();
    },
    fail,
  );
  // 관리자 지시 (할당·명령): 바꾸면 바로 표에 반영
  onSnapshot(
    CONTROL,
    (snap) => {
      control = snap.data() ?? {};
      if (dMac) renderDetail(); // 상세 창의 '처리 대기 중' 표시 갱신
      buildModules();
      renderSeats();
    },
    fail,
  );
  onSnapshot(
    collection(db, "places"),
    (snap) => {
      places = Object.fromEntries(snap.docs.map((d) => [d.id, d.data().name]));
      renderSeats();
    },
    fail,
  );
  // 장기 부재 기준 시간 (학생 화면과 같이 씀)
  onSnapshot(
    doc(db, "settings", "public"),
    (snap) => {
      setLongMin(snap.data()?.longMin);
      if (document.activeElement !== $("long-min"))
        $("long-min").value = longMin;
      renderSeats();
    },
    fail,
  );
  onSnapshot(
    collection(db, "users"),
    (snap) => {
      users = snap.docs.map((d) => ({ id: d.id, ...d.data() }));
      renderUsers();
    },
    fail,
  );
  setInterval(() => (buildModules(), renderSeats()), 30000);
}

// 표 안 버튼은 data-* 속성으로 구분 (문자열을 onclick에 끼워 넣지 않음)
// 위치 이름 저장: 비우면 지움
function savePlace(id, name) {
  name = name.trim();
  if (!id) return Promise.resolve(show("좌석 번호를 입력하세요.", true));
  const ref = doc(db, "places", id);
  return (name ? setDoc(ref, { name }) : deleteDoc(ref))
    .then(() =>
      show(
        name
          ? `${id} 좌석 위치를 '${name}'(으)로 저장했어요.`
          : `${id} 좌석 위치를 지웠어요.`,
      ),
    )
    .catch(fail);
}
// 모듈 → 좌석 할당. 그 좌석을 다른 모듈이 쓰고 있으면 그 모듈의 할당을 풀고 옮긴다
document.addEventListener("change", (ev) => {
  const sel = ev.target.closest("select.mod-seat");
  if (!sel) return;
  const seat = sel.value || null;
  const me = modules.find((m) => m.id === sel.dataset.mod);
  const other = seat && modules.find((m) => m.seat === seat && m.id !== me.id);
  if (
    other &&
    !confirm(`${seat} 좌석은 ${other.id}이 맡고 있어요. 이 모듈로 바꿀까요?`)
  ) {
    sel.blur();
    return renderModules();
  }
  // config/control.assign 에 {MAC: 좌석} 저장 → 마스터가 15초 안에 읽어 감
  const assign = { [me.id]: seat ?? deleteField() };
  if (other) assign[other.id] = deleteField();
  setDoc(CONTROL, { assign }, { merge: true })
    .then(() =>
      show(
        seat
          ? `${me.id} → ${seat} 좌석에 할당했어요. 15초 안에 반영돼요.`
          : `${me.id}의 할당을 풀었어요.`,
      ),
    )
    .catch(fail)
    .finally(() => sel.blur());
});

// 좌석 삭제: 위치 이름을 지우고, 맡은 모듈의 할당도 푼다 (상태는 마스터가 다음 업로드 때 뺌)
async function deleteSeat(id) {
  if (!confirm(`${id} 좌석을 삭제할까요? 학생 화면에서도 사라져요.`)) return;
  const b = writeBatch(db);
  b.delete(doc(db, "places", id));
  const assign = Object.fromEntries(
    Object.entries(control.assign ?? {})
      .filter(([, seat]) => seat === id)
      .map(([mac]) => [mac, deleteField()]),
  );
  if (Object.keys(assign).length) b.set(CONTROL, { assign }, { merge: true });
  await b
    .commit()
    .then(() => show(`${id} 좌석을 삭제했어요.`))
    .catch(fail);
}

// 명령 보내기: seq(지금 시각, 초)가 모듈의 ack보다 크면 마스터가 한 번 실행하고 ack를 올림
// extra: 설정 변경 값 { diffCm, holdSec, bright }
function sendCmd(mac, action, label, extra = {}) {
  // 1초 안에 연달아 보내도 번호가 겹치지 않게 이전 번호보다 크게
  const prev = Number(control.cmds?.[mac]?.seq ?? 0);
  const seq = Math.max(Math.floor(Date.now() / 1000), prev + 1);
  setDoc(
    CONTROL,
    { cmds: { [mac]: { action, seq, ...extra } } },
    { merge: true },
  )
    .then(() =>
      show(
        `${label}에 '${ACT[action]}' 명령을 보냈어요. 마스터가 처리하면 '대기 중'이 사라져요 (15초 안).`,
      ),
    )
    .catch(fail);
}

// 표 안 입력칸에서 Enter = 저장
document.addEventListener("keydown", (ev) => {
  if (ev.key === "Enter" && ev.target.classList.contains("place-in")) {
    const t = ev.target;
    t.blur();
    savePlace(t.dataset.place, t.value);
  }
});
// 새 좌석 위치 등록 (모듈이 아직 신호를 안 보낸 좌석도 미리)
$("place-add").onsubmit = (ev) => {
  ev.preventDefault();
  savePlace($("new-id").value.trim().toUpperCase(), $("new-name").value).then(
    () => $("place-add").reset(),
  );
};

document.addEventListener("click", (ev) => {
  const sv = ev.target.closest("button[data-save]");
  if (sv) return savePlace(sv.dataset.save, sv.previousElementSibling.value);
  const del = ev.target.closest("button[data-del]");
  if (del) return deleteSeat(del.dataset.del);
  const b = ev.target.closest(
    "button[data-cmd], button[data-forget], button[data-detail], button[data-dcmd], button[data-reset], button[data-ban]",
  );
  if (!b) return;
  const d = b.dataset;

  if (d.detail) return openDetail(d.detail);
  // 상세 창 버튼: 보고 있는 모듈에 바로 명령
  if (d.dcmd) {
    if (!confirm(`${dMac} 모듈에 '${ACT[d.dcmd]}' 명령을 보낼까요?`)) return;
    return sendCmd(dMac, d.dcmd, dMac);
  }

  // 좌석 명령: 그 좌석을 맡은 모듈(MAC) 앞으로 config/control.cmds 에 기록
  if (d.cmd) {
    const m = modules.find((x) => x.seat === d.seat);
    if (!m) return show(`${d.seat} 좌석에 할당된 모듈이 없어요.`, true);
    if (!confirm(`${d.seat} 좌석에 '${ACT[d.cmd]}' 명령을 보낼까요?`)) return;
    sendCmd(m.id, d.cmd, d.seat);
  }
  // 연결 해제: 마스터가 모듈을 목록에서 빼고, 모듈은 리셋 전까지 대기 (확장성 시연용)
  if (d.forget) {
    if (
      !confirm(
        `${d.forget} 모듈의 연결을 해제할까요? 모듈 리셋 버튼을 누르면 다시 붙어요.`,
      )
    )
      return;
    sendCmd(d.forget, "forget", d.forget);
  }

  // 비밀번호: 회원 메일로 재설정 링크 (브라우저에서 남의 비밀번호를 직접 바꿀 수 없음)
  if (d.reset && confirm(`${d.reset}로 비밀번호 재설정 메일을 보낼까요?`))
    sendPasswordResetEmail(auth, d.reset)
      .then(() =>
        show(
          `${d.reset}로 재설정 메일을 보냈어요. 스팸함도 확인하라고 알려 주세요.`,
        ),
      )
      .catch(fail);

  // 이용 정지: 정지된 회원은 다음에 화면을 열거나 로그인할 때 로그아웃됨
  if (d.ban) {
    const to = d.to === "true";
    if (!confirm(`${d.email} 계정을 ${to ? "이용 정지" : "정지 해제"}할까요?`))
      return;
    updateDoc(doc(db, "users", d.ban), { banned: to })
      .then(() => show(to ? "이용을 정지했어요." : "정지를 풀었어요."))
      .catch(fail);
  }
});

// ---------- 모듈 상세 창 ----------
// 열면 config/control.watch 에 "이 모듈을 2분까지 보는 중"을 적고 1분마다 연장한다.
// 마스터는 보는 중일 때만 live/detail 에 2초마다 올린다 (Firestore 쓰기 횟수 절약)
let dMac = null; // 보고 있는 모듈 MAC
let dLast = {}; // 마지막 상세 값
let dHist = []; // 그래프용 최근 값 [{ at, v: 거리, b: 기준, c: 차이 기준 }]
let dUnsub = null;
let dTimers = [];
let cfgFilled = false; // 설정 입력칸을 모듈의 지금 값으로 한 번 채웠는지
const HIST = 60; // 2초 × 60 = 2분

const watchOn = () =>
  setDoc(
    CONTROL,
    { watch: { mac: dMac, until: Math.floor(Date.now() / 1000) + 120 } },
    { merge: true },
  ).catch(fail);

function openDetail(mac) {
  dMac = mac;
  dLast = {};
  dHist = [];
  cfgFilled = false;
  $("d-title").textContent = `모듈 ${mac}`;
  watchOn();
  dTimers = [setInterval(watchOn, 60000), setInterval(renderDetail, 1000)];
  dUnsub = onSnapshot(
    doc(db, "live", "detail"),
    (snap) => {
      const d = snap.data();
      if (!d || d.module !== dMac) return; // 다른 모듈 값이 남아 있으면 무시
      const at = d.at?.toMillis?.();
      if (d.online && at && at !== dHist.at(-1)?.at)
        dHist = [
          ...dHist,
          { at, v: d.distance, b: d.baseline, c: d.diffCm },
        ].slice(-HIST);
      dLast = d;
      renderDetail();
    },
    fail,
  );
  renderDetail();
  $("detail").showModal();
}

// 창을 닫으면 보는 중 표시를 지워 마스터가 상세 업로드를 멈추게 한다
$("detail").addEventListener("close", () => {
  dTimers.forEach(clearInterval);
  dUnsub?.();
  setDoc(CONTROL, { watch: deleteField() }, { merge: true }).catch(() => {});
  dMac = null;
});
$("d-close").onclick = () => $("detail").close();

// 초 → "35초" / "4분 10초" / "2시간 5분"
const dur = (s) =>
  s < 60
    ? `${s}초`
    : s < 3600
      ? `${Math.floor(s / 60)}분 ${s % 60}초`
      : `${Math.floor(s / 3600)}시간 ${Math.floor((s % 3600) / 60)}분`;

const stat = (label, value, sub = "") =>
  `<div class="d-stat"><small>${label}</small><b>${value}</b><small>${sub}</small></div>`;

// 모듈이 왜 그 상태로 판정했는지 (module.ino의 judge()와 같은 순서)
function why(d) {
  const gap = Math.abs(d.distance - d.baseline);
  if (d.locked)
    return `관리자가 '${d.state}'(으)로 고정함 → 센서 무시 (아래 '상태 고정'에서 자동 판정으로 되돌리기)`;
  if (d.forced)
    return "강제 퇴실 후 다음 움직임이 있을 때까지 빈자리로 유지 중";
  if (d.motionAgo >= 0 && d.motionAgo < d.holdSec)
    return `${d.motionAgo}초 전에 움직임 → ${d.holdSec}초 안이라 사용중`;
  if (!d.distance)
    return "반사파를 못 받아 물체를 판단할 수 없음 → 빈자리로 봄";
  if (gap > d.diffCm)
    return `움직임 없음 + 기준과 ${gap}cm 차이(기준 ${d.diffCm}cm 초과) → 물건만 있어 자리비움`;
  return `움직임 없음 + 기준과 ${gap}cm 차이(기준 ${d.diffCm}cm 이하) → 빈자리`;
}

// 최근 2분 거리 그래프 (0cm = 반사파 없음은 선을 끊는다)
function chart() {
  const h = dHist;
  if (!h.length) return ($("d-chart").innerHTML = "");
  const { b, c } = h.at(-1);
  const top = Math.max(...h.map((p) => p.v), b + c) * 1.15 || 100;
  const y = (v) => (100 - (v / top) * 100).toFixed(1);
  const x = (i) => (((i + HIST - h.length) / (HIST - 1)) * 300).toFixed(1);
  const lines = [];
  let cur = [];
  h.forEach((p, i) => {
    if (p.v) cur.push(`${x(i)},${y(p.v)}`);
    else if (cur.length) (lines.push(cur), (cur = []));
  });
  if (cur.length) lines.push(cur);
  $("d-chart").innerHTML =
    `<rect class="band" x="0" width="300" y="${y(b + c)}" height="${y(Math.max(b - c, 0)) - y(b + c)}"/>` +
    `<line class="base" x1="0" x2="300" y1="${y(b)}" y2="${y(b)}"/>` +
    lines
      .map((l) => `<polyline class="dist" points="${l.join(" ")}"/>`)
      .join("");
}

function renderDetail() {
  if (!dMac) return;
  const d = dLast;
  const at = d.at?.toMillis?.();
  // 처리 안 된 명령이 있으면 버튼을 잠근다 (명령 칸이 하나라 덮어쓰지 않게)
  const m = modules.find((x) => x.id === dMac);
  const c = control.cmds?.[dMac];
  const wait = c && m && Number(c.seq) > m.ack ? c.action : null;
  $("d-pending").textContent = wait
    ? `'${ACT[wait] ?? wait}' 처리 대기 중…`
    : "";
  document
    .querySelectorAll("#detail [data-dcmd], #d-cfg button, #d-lock button")
    .forEach((x) => (x.disabled = !!wait));

  if (!at) {
    $("d-fresh").textContent =
      "마스터가 값을 보내기 시작할 때까지 기다리는 중 (최대 15초)";
    $("d-stats").innerHTML = "";
    $("d-why").textContent = "";
    return chart();
  }
  const age = Math.max(0, Math.round((Date.now() - at) / 1000));
  if (!d.online) {
    $("d-fresh").textContent = "이 모듈이 지금 마스터와 끊겨 있어요";
    $("d-stats").innerHTML = "";
    $("d-why").textContent = "";
    return chart();
  }
  $("d-fresh").textContent =
    age > 10 ? `${age}초 전 값 (갱신이 늦어지고 있어요)` : `${age}초 전 값`;
  const gap = d.distance ? d.distance - d.baseline : null;
  const sig = d.rssi > -60 ? "좋음" : d.rssi > -75 ? "보통" : "약함";
  $("d-stats").innerHTML =
    stat(
      "지금 거리",
      d.distance ? `${d.distance} cm` : "0",
      d.distance ? "" : "반사파 못 받음",
    ) +
    stat(
      "기준 거리",
      `${d.baseline} cm`,
      gap == null ? "" : `차이 ${gap > 0 ? "+" : ""}${gap} cm`,
    ) +
    stat(
      "PIR",
      `<span class="dot ${d.pir ? "on" : ""}"></span>${d.pir ? "감지 중" : "조용함"}`,
      d.motionAgo < 0
        ? "켜진 뒤 움직임 없음"
        : `마지막 움직임 ${dur(d.motionAgo)} 전`,
    ) +
    stat(
      "판정",
      `<span class="pill ${{ 빈자리: "free", 사용중: "busy", 자리비움: "away" }[d.state] ?? "off"}">${esc(d.state)}</span>`,
      d.locked ? "관리자 고정" : "센서 자동",
    ) +
    stat("신호 세기", `${d.rssi} dBm`, sig) +
    stat("켜진 시간", dur(d.uptime));
  $("d-why").textContent = why(d);
  chart();
  // 설정 입력칸: 처음 한 번, 또는 설정 적용 후 모듈이 새 값을 보고하면 채운다
  if (!cfgFilled && !$("d-cfg").contains(document.activeElement)) {
    $("c-diff").value = d.diffCm;
    $("c-hold").value = d.holdSec;
    $("c-bright").value = d.bright;
    cfgFilled = true;
  }
  // 상태 고정 선택칸: 고르는 중이 아니면 모듈의 지금 상태에 맞춘다
  if (document.activeElement !== $("c-lock"))
    $("c-lock").value = d.locked ? STATE_LABEL.indexOf(d.state) : -1;
}

// 상태 고정 / 자동 판정으로 되돌리기
$("d-lock").onsubmit = (ev) => {
  ev.preventDefault();
  const state = +$("c-lock").value;
  const text =
    state < 0
      ? "자동 판정(센서)으로 되돌릴까요?"
      : `'${STATE_LABEL[state]}'(으)로 고정할까요? 해제할 때까지 센서를 무시해요.`;
  if (!confirm(`${dMac} 모듈을 ${text}`)) return;
  sendCmd(dMac, "force", dMac, { state });
  $("c-lock").blur();
};

$("d-cfg").onsubmit = (ev) => {
  ev.preventDefault();
  const v = {
    diffCm: +$("c-diff").value,
    holdSec: +$("c-hold").value,
    bright: +$("c-bright").value,
  };
  if (
    !confirm(
      `${dMac} 모듈 설정을 바꿀까요?\n거리 차이 ${v.diffCm}cm · 움직임 유지 ${v.holdSec}초 · 밝기 ${v.bright}`,
    )
  )
    return;
  sendCmd(dMac, "config", dMac, v);
  cfgFilled = false; // 모듈이 바뀐 값을 보고하면 다시 채움
};

// 장기 부재 기준 시간 저장: 학생 화면·관리자 화면이 바로 반영
$("long-form").onsubmit = (ev) => {
  ev.preventDefault();
  const v = Math.round(+$("long-min").value);
  setDoc(doc(db, "settings", "public"), { longMin: v }, { merge: true })
    .then(() => show(`자리비움이 ${v}분 넘으면 장기 부재로 표시해요.`))
    .catch(fail)
    .finally(() => $("long-min").blur());
};
