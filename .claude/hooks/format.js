// PostToolUse 훅: 방금 수정된 파일 하나만 prettier로 포맷 (jq 없이 node로 stdin 파싱)
const { execSync } = require("child_process");

let input = "";
process.stdin.on("data", (c) => (input += c));
process.stdin.on("end", () => {
  try {
    const d = JSON.parse(input);
    const file = d.tool_response?.filePath || d.tool_input?.file_path;
    if (!file) return;
    // --ignore-unknown: prettier가 모르는 확장자는 조용히 건너뜀
    execSync(`npx --yes prettier --write --ignore-unknown "${file}"`, {
      stdio: "ignore",
    });
  } catch {
    // 포맷 실패가 편집 작업을 막지 않도록 무시
  }
});
