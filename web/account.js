// 회원 정보(users/{uid})를 만들거나 갱신하고, 정지된 계정이면 로그아웃시킨다
import { auth, db } from "./firebase.js";
import { signOut } from "https://www.gstatic.com/firebasejs/11.0.2/firebase-auth.js";
import {
  doc,
  getDoc,
  setDoc,
  updateDoc,
  serverTimestamp,
} from "https://www.gstatic.com/firebasejs/11.0.2/firebase-firestore.js";

// 정상이면 true, 정지된 계정이면 로그아웃 후 false
export async function checkIn(user) {
  const ref = doc(db, "users", user.uid);
  const snap = await getDoc(ref);
  if (!snap.exists()) {
    await setDoc(ref, {
      email: user.email,
      name: user.displayName ?? "",
      createdAt: serverTimestamp(),
      lastLogin: serverTimestamp(),
      banned: false,
    });
    return true;
  }
  if (snap.data().banned) {
    await signOut(auth);
    return false;
  }
  await updateDoc(ref, { lastLogin: serverTimestamp() });
  return true;
}
