// 로그인 화면: 로그인·회원가입 후 관리자는 관리자 화면, 나머지는 좌석 보기로 보낸다
import { auth } from "./firebase.js";
import {
  createUserWithEmailAndPassword,
  signInWithEmailAndPassword,
  sendPasswordResetEmail,
  GoogleAuthProvider,
  signInWithPopup,
  signInWithRedirect,
  onAuthStateChanged,
} from "https://www.gstatic.com/firebasejs/11.0.2/firebase-auth.js";
import { $, DOMAIN, ADMIN, realMail } from "./seat.js";
import { checkIn } from "./account.js";

const show = (msg, ok) => {
  $("msg").textContent = msg;
  $("msg").classList.toggle("ok", !!ok);
};

// 자주 나오는 오류 코드를 한국어로
const ERR = {
  "auth/invalid-credential": "이메일 또는 비밀번호가 맞지 않아요.",
  "auth/email-already-in-use": "이미 가입된 이메일이에요.",
  "auth/weak-password": "비밀번호는 6자 이상이어야 해요.",
  "auth/invalid-email": "이메일 형식이 올바르지 않아요.",
  "auth/missing-email": "이메일을 먼저 입력하세요.",
  "auth/too-many-requests": "시도가 너무 많아요. 잠시 뒤에 다시 해 주세요.",
  "auth/network-request-failed": "인터넷 연결을 확인해 주세요.",
};
const fail = (e) => show(ERR[e.code] ?? "오류: " + e.code);
// 아이디만 치면 도메인을 붙인다: admin → admin@library-seat.com
const emailOf = () => {
  const id = $("email").value.trim();
  return id.includes("@") ? id : id + DOMAIN;
};

// 회원가입 때 @ 없이 아이디만 쓰면 비밀번호 찾기가 안 된다고 미리 알림
const warnId = () =>
  ($("id-warn").hidden = !(mode === "signup" && $("email").value.trim() && !$("email").value.includes("@")));
$("email").oninput = () => warnId();

// 로그인 / 회원가입 탭 전환
let mode = "login";
document.querySelectorAll(".tab").forEach((t) => {
  t.onclick = () => {
    mode = t.dataset.mode;
    document
      .querySelectorAll(".tab")
      .forEach((x) => x.classList.toggle("on", x === t));
    $("submit").textContent = mode === "login" ? "로그인" : "회원가입";
    $("pw2-row").hidden = mode === "login";
    warnId();
    $("pw2").required = mode === "signup";
    $("pw").autocomplete =
      mode === "login" ? "current-password" : "new-password";
    show("");
  };
});

$("form").onsubmit = (ev) => {
  ev.preventDefault();
  if (mode === "signup" && $("pw").value !== $("pw2").value)
    return show("비밀번호 확인이 일치하지 않아요.");
  const fn =
    mode === "login"
      ? signInWithEmailAndPassword
      : createUserWithEmailAndPassword;
  fn(auth, emailOf(), $("pw").value).catch(fail);
};

// 구글: 팝업이 막히면(주로 폰) 페이지 이동 방식으로 다시
$("google").onclick = () =>
  signInWithPopup(auth, new GoogleAuthProvider()).catch((e) =>
    e.code === "auth/popup-blocked"
      ? signInWithRedirect(auth, new GoogleAuthProvider())
      : e.code === "auth/popup-closed-by-user"
        ? show("")
        : fail(e),
  );

// 비밀번호 찾기: 실제 메일 주소로 가입한 계정만 가능
$("forgot").onclick = () => {
  const email = emailOf();
  if (!$("email").value.trim())
    return show("위 칸에 가입한 이메일을 먼저 입력하세요.");
  if (!realMail(email))
    return show(
      "아이디로 가입한 계정은 메일을 받을 수 없어요. 관리자에게 문의하세요.",
    );
  sendPasswordResetEmail(auth, email)
    .then(() =>
      show(`${email}로 재설정 메일을 보냈어요. 스팸함도 확인하세요.`, true),
    )
    .catch(fail);
};

// 로그인되면: 회원 정보 확인(정지면 로그아웃) → 화면 이동
onAuthStateChanged(auth, async (user) => {
  if (!user) return;
  try {
    if (!(await checkIn(user)))
      return show("관리자가 이용을 정지한 계정이에요.");
    location.href = user.email === ADMIN ? "admin.html" : "index.html";
  } catch (e) {
    fail(e);
  }
});
