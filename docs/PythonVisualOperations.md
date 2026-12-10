# Python 영상 객체 API

`iivisualcodec` Python 모듈은 C++ 객체의 메모리 기반 실행 계약을 제공한다.
RGBA 픽셀과 마스크는 Python `bytes`에서 소유형 데이터 객체로 복사하며 반환한
메시·마스크·번들도 Python이 소유한다. 오류는 Python 예외로 전달한다.
파일 저장, 모델 공급, 추적 상태와 실행 순서는 Python 호출자가 관리한다.

Video 구성의 `decode_audio(data, stream_index, ...)`는 컨테이너 바이트와 실제 스트림 인덱스를 받아 샘플레이트·채널 수·시간 기준·코덱 및 PTS가 있는 PCM 블록을 반환한다. 블록의 `samples_f32_native`는 호스트 바이트 순서의 인터리브 float32 바이트이며 호출자가 소유한다. 입력·디코딩 크기와 샘플·블록·패킷 예산을 인자로 제한한다. 리샘플링과 장치 출력을 수행하지 않으며 미지원 입력은 예외로 보고한다.

정지 이미지·공간·영상 인식·메시 객체는 기본 구성요소이며 동영상 탐지와
장면 번들 교환은 각각 Video와 Asset3D를 빌드한 경우에만 제공한다.
`SubjectSegmentationBackend`와 `SkySegmentationBackend`의 호출자 구현은
정해진 이미지와 마스크 계약을 따라야 한다. 이 인터페이스만으로 내장 모델이
준비되었다고 간주하지 않는다.

데스크톱 빌드는 기본적으로 Python 확장을 포함한다. `python3 -B
tools/prepare_python_bindings.py`는 BSD-3-Clause 라이선스의 pybind11 3.0.1을
고정 SHA-256으로 검증해 `resources/dependencies/`에 준비한다. Python 개발
헤더가 필요하며 `IIVISUALCODEC_PYTHON=OFF`로 확장을 제외할 수 있다.
iOS·Emscripten에서는 기본적으로 확장을 빌드하지 않는다. 설치된 확장은
설치 접두사의 `lib/python`에서 가져온다.
예를 들어 `iivisualcodec.JpegExportPreset().execute(90, 0xffffff)`는 JPEG
설정을 반환한다. Video·Asset3D를 포함한 확장은 기존 네이티브 백엔드 공유
라이브러리도 필요하다. Windows에서는 설치된 DLL 디렉터리를 Python 호출자가
검색 경로에 추가해야 한다.
