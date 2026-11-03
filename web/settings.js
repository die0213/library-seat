// 내 설정: 이름·비밀번호 변경, 회원 탈퇴 (로그인한 본인 계정만)
import { auth, db } from "./firebase.js";
import {
  signOut,
  onAuthStateChanged,
  updateProfile,
  updatePassword,
  deleteUser,
  EmailAuthProvider,
  GoogleAuthProvider,
  reauthenticateWithCredential,
  reauthenticateWithPopup,
} from "https://www.gstatic.com/firebasejs/11.0.2/firebase-auth.js";
import {
  doc,
  updateDoc,
  deleteDoc,
} from "https://www.gstatic.com/firebasejs/11.0.2/firebase-firestore.js";
import { $, ADMIN } from "./seat.js";
import { checkIn } from "./account.js";

const show = (msg) => ($("msg").textContent = msg);
const ERR = {
  "auth/invalid-credential": "지금 비밀번호가 맞지 않아요.",
  "auth/weak-password": "새 비밀번호는 6자 이상이어야 해요.",
  "auth/popup-closed-by-user": "구글 확인 창이 닫혔어요.",
};
const fail = (e) => show(ERR[e.code] ?? "실패: " + e.code);

let user;
const isGoogle = () =>
  user.providerData.some((p) => p.providerId === "google.com");

$("logout").onclick = () =>
  signOut(auth).then(() => (location.href = "index.html"));

// 로그인 안 했으면 로그인 화면으로
onAuthStateChanged(auth, async (u) => {
  if (!u) return (location.href = "login.html");
  // 회원 정보가 없으면 만들고, 정지된 계정이면 로그아웃
  if (!(await checkIn(u).catch(() => true))) return (location.href = "login.html");
  user = u;
  $("page").hidden = false;
  $("email").textContent = u.email;
  $("provider").textContent = isGoogle() ? "구글 계정" : "이메일·비밀번호";
  $("name").value = u.displayName ?? "";
  $("pw-card").hidden = isGoogle();
  if (u.email === ADMIN) $("back").href = "admin.html";
});

// 이름: 로그인 정보와 회원 정보(users) 둘 다 바꾼다
$("name-form").onsubmit = async (ev) => {
  ev.preventDefault();
  const name = $("name").value.trim();
  try {
    await updateProfile(user, { displayName: name });
    await updateDoc(doc(db, "users", user.uid), { name });
    show("이름을 바꿨어요.");
  } catch (e) {
    fail(e);
  }
};

// 비밀번호: 보안상 지금 비밀번호로 한 번 더 확인한 뒤 바꾼다
$("pw-form").onsubmit = async (ev) => {
  ev.preventDefault();
  try {
    await reauthenticateWithCredential(
      user,
      EmailAuthProvider.credential(user.email, $("pw-now").value),
    );
    await updatePassword(user, $("pw-new").value);
    $("pw-form").reset();
    show("비밀번호를 바꿨어요.");
  } catch (e) {
    fail(e);
  }
};

// 탈퇴: 본인 확인 → 회원 정보 삭제 → 계정 삭제
$("delete").onclick = async () => {
  if (user.email === ADMIN)
    return show("관리자 계정은 여기서 탈퇴할 수 없어요.");
  if (!confirm("정말 탈퇴할까요? 되돌릴 수 없어요.")) return;
  try {
    if (isGoogle())
      await reauthenticateWithPopup(user, new GoogleAuthProvider());
    else {
      const pw = prompt("확인을 위해 지금 비밀번호를 입력하세요");
      if (!pw) return;
      await reauthenticateWithCredential(
        user,
        EmailAuthProvider.credential(user.email, pw),
      );
    }
    await deleteDoc(doc(db, "users", user.uid));
    await deleteUser(user);
    location.href = "index.html";
  } catch (e) {
    fail(e);
  }
};
