# iiVisualCodec 에이전트 진입점

- 이 프로젝트의 작업 규칙은 [AGENTS.md](AGENTS.md)와 Workspace 지침을 따른다.
- 사람용 문서와 구조화된 에이전트 문서는 [문서 색인](docs/agent-index.json)에서 찾는다. Markdown 원문이 최신 계약이다.
- 비디오·오디오 인코딩과 한도는 [비디오와 공간 비디오](docs/Video.md), Python 호출은 [Python 영상 객체 API](docs/PythonVisualOperations.md)를 따른다.
- iiSDKBuilder를 빌드 진입점으로 사용하고 산출물은 `build/`, 필요한 입력과 의존성은 `resources/`에 둔다. 실제 앱이나 GUI 실행은 명시적으로 요청된 경우에만 한다.
- Workspace에서 `python3 -B Docs/SyncAgentDocuments.py SDK/iiVisualCodec`로 등록된 진입 문서의 파생본을 동기화한다.

---
작성: Codex (GPT-6) · 2026-12-13 19:20 KST

## 작성·변경 기록

- 작성: Codex | 2026-12-13T19:20:09+09:00 | 누락된 에이전트 진입점을 현재 규칙과 문서 색인에 연결한다.
