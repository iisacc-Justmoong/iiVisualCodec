# 의존성과 패키지 전달

표준 FFmpeg 부트스트랩은 비디오 코덱 외에 오디오 디코더와 Opus에 필요한 공유 `swresample`을 명시적으로 빌드한다. OpenH264와 FFmpeg의 pkg-config 파일은 각 파일의 설치 위치를 기준으로 prefix를 해석하도록 기록해 Workspace를 옮겨도 이전 경로를 참조하지 않게 한다. 이 설정은 새로 빌드한 키트에 적용되며 기존 공유 라이브러리를 자동으로 교체하지 않는다. 소비 제품은 새 키트의 런타임 의존성도 함께 배치해야 한다.

0.4는 Geometry·Asset3D·CAD를 추가한다. Assimp 6.0.5와 OCCT 8.0.1은 공식 소스 archive 및 SHA-256을 고정한다. 각각 `bootstrap_dependencies.py --only 3d`, `--only cad`로 빌드한다. 공통 Geometry만 요청하면 두 백엔드와 OpenCV·FFmpeg·OpenUSD를 탐색하지 않는다. 기존 스테이지에는 `python3 -B tools/stage_package.py --refresh-geometry --destination resources/staging/relocated` 후 `cmake --install build --prefix "$PWD/resources/staging/relocated"`로 새 모듈을 합친다.

OCCT는 공유 라이브러리이며 LGPL 본문·헤더 예외·정확한 원본 archive·실제 빌드 명령을 함께 제공한다. Assimp의 BSD 고지도 동봉한다. OCCT 8.0의 STEP/IGES가 요구하는 XCAF·TKV3d 등의 내부 종속성은 빌드하지만 Qt·OpenGL 렌더러·Draw·샘플은 비활성화한다. Assimp는 지정된 importer/exporter와 시스템 zlib를 사용하고 Draco·도구·샘플·상류 테스트는 제외한다. 현재 검증은 GeometryVerification.md에 있다.

0.3은 Vision·OpenCV 구성요소도 제공한다. OpenCV 4.14.0은 같은 체크섬 매니페스트에 고정하고 `bootstrap_dependencies.py --only opencv`로 독립 빌드한다. 전체 bootstrap과 새 패키지 staging은 OpenCV 헤더·공유 라이브러리·CMake export·재배포 고지를 포함한다. 기존 스테이지에는 `python3 -B tools/stage_package.py --refresh-opencv --destination resources/staging/relocated`로 OpenCV payload를 합칠 수 있다.

Image-only·Vision-only·Geometry-only 소비자는 선택하지 않은 백엔드 검색을 끈 상태에서 별도로 빌드·실행한다. 전체 소비자는 설치된 타깃으로 미디어·AI·3D·CAD 계약과 통합 예제를 실행한다. 자동 감사는 tests/package_audit.py에 있다. VisionVerification.md는 0.3 당시 기록이다.

공개 CMake 패키지는 iiVisualCodec 0.4.2이다. Image·Spatial·Video·USD·Vision·OpenCV·Geometry·Asset3D·CAD를 COMPONENTS로 선택할 수 있고, 생략하면 빌드에 포함된 전체 기능을 가져온다. Image만 요청하면 FFmpeg·OpenUSD를 검색하지 않는다. `iiVisualCodec::iiVisualCodec`은 요청된 구성요소의 aggregate 타깃이다. 이전 `find_package(iiImageCodec 0.1)`/`iiImageCodec::iiImageCodec`/헤더·네임스페이스는 새 Image 구현으로 전달한다. 정적 라이브러리의 ABI가 같다고 보장하는 장치가 아니므로 소비 코드는 새 키트로 재빌드한다.

macOS 소비자에서 CMake가 비시스템 PNG 프레임워크를 선택하면 `-F` 검색 경로만으로는
실행 시 프레임워크를 찾을 수 없다. 패키지는 실제 선택된 프레임워크 부모 디렉터리를
소비자 링크의 런타임 검색 경로로 전달한다. 정적 PNG 키트를 우선하려면 기존 예제의
`CMAKE_FIND_FRAMEWORK=LAST`를 사용할 수 있다. 런타임 검사는 `DYLD_LIBRARY_PATH`와
`DYLD_FRAMEWORK_PATH`에 의존하지 않는다. 이 경로는 구성 시 발견한 절대경로이다.
프레임워크나 앱을 다른 위치로 배포할 때는 제품이 프레임워크를 함께 배치하고
앱의 배포용 런타임 검색 경로를 설정해야 하며, 이 설정만으로 이동 가능한 앱이
보장되지는 않는다.

## 재현 가능한 백엔드 빌드

비디오 백엔드의 FFmpeg 설정은 자동 의존성 탐지를 끄므로 PNG 인코더와 디코더에
필요한 zlib를 명시적으로 활성화한다. zlib 헤더와 라이브러리를 빌드 환경에서 찾을
수 없으면 FFmpeg 설정이 실패한다. 이 옵션은 새로 빌드하는 백엔드에 적용되며 기존
설치 라이브러리를 변경하지 않는다.

2026-12-03에 호스트의 MinGW GCC로 FFmpeg 8.0.1을 Windows x86-64 대상으로
구성해 zlib와 PNG 인코더·디코더, OpenH264 인코더가 켜지는 것을 확인했다. 이 검사는
NASM이 없는 호스트에서 x86 어셈블리를 비활성화한 설정 검사이며 FFmpeg 라이브러리의
빌드나 Windows 게스트 실행은 아니다. `bootstrap_dependencies.py`의 Windows 직접
빌드는 여전히 지원하지 않는다. SDK 자체는 iiSDKBuilder 빌드와 CTest 28개가 통과했다.

중단된 CMake 백엔드는 `--resume --only cad --jobs 8`처럼 기존 설정을 재사용할 수 있다. 소스·설치 prefix·캐시에 남은 빌드 옵션의 일치를 검사하고 캐시 SHA-256 및 선언된 설정 인자를 provenance에 기록한다. 상류가 제거한 미사용 스위치는 비교에서 제외하므로 새로운 기능 구성을 바꾸려면 `--resume` 없이 다시 구성한다. 이 옵션은 이미 구성된 소스 빌드에만 사용한다.

`tools/dependencies.json`이 공식 소스 URL·버전·SHA-256을 고정한다. `tools/bootstrap_dependencies.py`는 다운로드·체크섬 검사·추출 경로 검사 후 원본 archive·소스·로그·설치 prefix를 `resources/dependencies/`에 둔다. 컴파일 중간 결과는 `build/dependency-build/`에 둔다. 라이브러리별 provenance JSON에 실행한 명령을 기록한다. OpenH264는 BSD 소프트웨어 H.264 인코더이다. FFmpeg는 공유 LGPL 구성으로 네트워크·GPL·nonfree·자동 외부 라이브러리 탐색을 끈다. OpenUSD는 Python·이미징·렌더러를 제외한 네이티브 장면 라이브러리이며 oneTBB를 사용한다. C++ 라이브러리는 Python 인터프리터를 실행하지 않는다.

```sh
python3 -B tools/bootstrap_dependencies.py --jobs 4
export PKG_CONFIG_PATH="$PWD/resources/dependencies/prefix/lib/pkgconfig"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$PWD/resources/dependencies/prefix;$PWD/../build/congregation-native/prefix" \
  -DCMAKE_FIND_FRAMEWORK=LAST -DCMAKE_DISABLE_FIND_PACKAGE_Qt5=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure
```

image 네이티브 키트는 iiSDKBuilder/tools/build_native_kit.py가 만든 PNG·JPEG·WebP·TIFF 정적 라이브러리·헤더·CMake export와 라이선스를 제공한다. 시스템 패키지를 이용해 소스 빌드할 수도 있지만 배포 시 실제 연결된 라이브러리와 그 라이선스·동적 의존성을 확인해야 한다. Video는 FFmpeg 8 이상에 해당하는 libavformat/libavcodec 62, libavutil 60, libswscale 9 이상의 패키지 API를 사용한다. 네이티브 Windows FFmpeg bootstrap은 MSYS2 도구 환경에서 따로 구성하고 CMake/pkg-config로 연결해야 한다. macOS의 실행 성공은 다른 플랫폼 실행 증거가 아니다.

정적 Image 패키지는 빌드 당시 사용한 libjpeg ABI 버전을 CMake 패키지에 기록하고, 소비자에게 동일한 ABI의 JPEG 라이브러리를 요구한다. 예를 들어 ABI 62로 컴파일한 코덱에 ABI 80 라이브러리를 연결하면 링크가 성공해도 JPEG 읽기와 쓰기가 실패한다. 헤더와 라이브러리는 같은 네이티브 키트에서 선택하고, 다른 ABI의 설치본으로 교체할 때는 코덱도 다시 빌드해야 한다. TIFF 등 다른 네이티브 의존성이 로드하는 JPEG 라이브러리까지 함께 확인해야 하며, 패키지의 직접 의존성 검사만으로 모든 플랫폼의 심볼 충돌이 해결되는 것은 아니다. 공유 Image 패키지는 자체 연결을 사용한다. 이전에 설치된 패키지에는 이 검사 정보가 없을 수 있으므로 업데이트 전에는 소비자에서 JPEG 왕복 검사를 수행해야 한다.

## 독립 패키지와 경로 이동 검사

`cmake --install`은 SDK 래퍼를 설치한다. `tools/stage_package.py`는 backend prefix 및 지정 image prefix에서 필요한 정적 이미지 코덱·헤더·export·라이선스와 SDK를 모아 `resources/staging/` 하위 배포 prefix를 만든다. 기존 출력 디렉터리와 이 루트 밖의 목적지를 거절한다. 기본 image prefix는 SDK/build/congregation-native/prefix이다. 현재 staging 도구의 정적 이미지 라이브러리 파일 목록은 해당 POSIX 네이티브 키트용이며 다른 툴체인의 파일명은 별도로 구성해야 한다.

```sh
python3 -B tools/stage_package.py --destination resources/staging/package
```

소비자 검사는 사용 중인 빌드가 없을 때 `build/`를 소비자 설정으로 교체하여 수행하고, 검사가 끝나면 모듈 빌드를 다시 구성한다. 이미지 전용 소비자는 `-DVISUAL_IMAGE_ONLY=ON`으로 구성한다. 테스트 파일은 `resources/.t/`의 임시 공간에서 생성하고 검사 후 정리한다. 과거 다중 빌드와 JUnit 파일을 전제로 하는 `tests/package_audit.py`는 과거 검증 기록용이며 현재 클린 빌드의 자동 검사는 아니다.

## 라이선스와 소스 자료

SDK 자체는 MIT이다. OpenH264·OpenUSD·oneTBB의 재배포 라이선스·고지는 각각 원본의 LICENSE/NOTICE에서 가져온다. FFmpeg를 포함한 패키지는 GPL/nonfree를 비활성화한 공유 라이브러리, 실제 configure 명령, 고정된 원본 소스 archive, LGPL 고지를 포함한다. FFmpeg 공식 지침은 [공식 라이선스 안내](https://ffmpeg.org/legal.html)를 따른다. 최종 제품에서의 라이브러리 교체·재링크 조건, 고지와 소스 제공은 제품 배포자가 유지해야 한다. 외부 FFmpeg 도구를 사용한 테스트와 SDK가 링크하는 LGPL FFmpeg는 구분한다.

OpenUSD의 빌드 선택과 필수 의존성은 [공식 빌드 문서](https://github.com/PixarAnimationStudios/OpenUSD/blob/v26.11.1/BUILDING.md)에 근거한다. 사용자 설치본 ~/.local과 실행 중인 제품 앱은 staging 단계에서 수정하지 않는다.

macOS Video 키트의 최소 지원 버전은 FFmpeg뿐 아니라 OpenH264를 비롯한 모든 공유 라이브러리에서 확인한다. 기존 바이너리는 배포 대상 환경 변수만 바꿔서는 수정되지 않으므로 필요한 경우 `build/`의 새 빌드 디렉터리에서 다시 빌드한다. 로컬 OpenH264 2.6.0은 macOS 12 대상으로 재빌드하여 기존 공개 심볼과 디코더 생성, FFmpeg를 통한 H.264 인코딩·디코딩을 현재 macOS 호스트에서 확인했다. macOS 12 장치에서의 실행 검증은 별도로 필요하다.
