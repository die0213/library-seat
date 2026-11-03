// PreToolUse 훅: 되돌리기 어려운 셸 명령을 실행 전에 차단
const BLOCKED = [
  [/\brm\b(?=.*\s-\w*r)(?=.*\s-\w*f)/i, "rm -rf"],
  [/\bgit\s+push\b.*(--force(?!-with-lease)|\s-f\b)/i, "git push --force"],
  [/\bgit\s+reset\s+--hard\b/i, "git reset --hard"],
  [/\bgit\s+clean\s+-\w*f/i, "git clean -f"],
  [/\bRemove-Item\b(?=.*-Recurse)(?=.*-Force)/i, "Remove-Item -Recurse -Force"],
];

let input = "";
process.stdin.on("data", (c) => (input += c));
process.stdin.on("end", () => {
  let cmd = "";
  try {
    cmd = JSON.parse(input).tool_input?.command || "";
  } catch {
    return; // 입력을 못 읽으면 차단하지 않고 통과
  }
  const hit = BLOCKED.find(([re]) => re.test(cmd));
  if (!hit) return;
  console.log(
    JSON.stringify({
      hookSpecificOutput: {
        hookEventName: "PreToolUse",
        permissionDecision: "deny",
        permissionDecisionReason: `위험 명령 차단 (${hit[1]}): 필요하면 사용자가 터미널에서 직접 실행하세요.`,
      },
    }),
  );
});
