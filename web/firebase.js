// Firebase 연결: 앱 설정값은 공개돼도 되는 값 (접근 제한은 firestore.rules가 담당)
import { initializeApp } from "https://www.gstatic.com/firebasejs/11.0.2/firebase-app.js";
import { getAuth } from "https://www.gstatic.com/firebasejs/11.0.2/firebase-auth.js";
import { getFirestore } from "https://www.gstatic.com/firebasejs/11.0.2/firebase-firestore.js";

const app = initializeApp({
  apiKey: "AIzaSyCgZrG42xqQfCFtZ4oWbaqbPF6JUMUfTBs",
  authDomain: "library-seat-6bcba.firebaseapp.com",
  projectId: "library-seat-6bcba",
  storageBucket: "library-seat-6bcba.firebasestorage.app",
  messagingSenderId: "283771991512",
  appId: "1:283771991512:web:1d041f4501f1981d1d2ead",
});

export const auth = getAuth(app);
export const db = getFirestore(app);
