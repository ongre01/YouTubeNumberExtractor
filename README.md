# YouTube 품번 후보 추출기 (Qt Widgets) — v1.2

여러 YouTube 영상 URL에서 **공식 YouTube Data API v3**로 공개 댓글을 조회하고, 7~8자리 숫자 및 숫자 뒤 `_`가 붙은 품번 후보를 찾는 Windows/Qt 데스크톱 도구입니다. 본 프로그램은 영상/댓글을 스크래핑하지 않습니다.

## 주요 기능

- 영상 URL 다중 입력 (`watch?v=`, `youtu.be/`, `shorts/`, `live/`, `embed/`, Video ID)
- URL 형식 검사 및 중복 제거
- 영상 제목 / 업로더 채널 ID 획득 (`videos.list`)
- 비동기 댓글 조회 (`commentThreads.list`, 최대 100댓글/페이지, 1~20페이지)
- 업로더가 작성한 댓글 우선 후보 정렬, 독립된 한 줄에 표시된 번호 우선 정렬
- 7~8자리 숫자, `4845618_` 같은 끝의 `_` 허용
- 후보 댓글 원문, 작성자, YouTube 댓글 링크 표시
- `OneJAV .torrent 일괄 저장`: 모든 영상의 품번 후보를 중복 없이 검색해 시스템 다운로드 폴더에 메타데이터 파일 저장
- 클립보드 TSV 복사, UTF-8 BOM CSV 저장, 조회 중단
- **종료 시 YouTube URL 목록·댓글 페이지 수·API 키 저장**, 다음 실행 시 자동 복원
- **Windows 11: API 키는 DPAPI로 암호화한 데이터만 INI에 저장** (평문 키 저장하지 않음, 로그에 기록하지 않음)

> 중요: YouTube Data API에는 `isPinned` 속성이 **없습니다.** 영상 업로더가 작성한 댓글이 고정 댓글이라는 보장은 없습니다. 추출한 번호는 모두 후보이며, 댓글 검색 범위가 제한되면 다른 후보를 놓칠 수 있습니다.

## 환경

- Qt 6.x (`Qt Widgets`, `Qt Network`)
- C++17, qmake / Qt Creator
- Windows 11 기준 설계; macOS 및 Linux 빌드도 Qt 6 환경에서 가능
- Google Cloud의 **YouTube Data API v3** 활성화 및 API Key 필요
- 대상 YouTube 영상에 공개 댓글이 있어야 함

## API 키 발급

1. [Google Cloud Console](https://console.cloud.google.com/)에서 프로젝트 생성 또는 선택.
2. `API 및 서비스 > 라이브러리`에서 **YouTube Data API v3** 활성화.
3. `API 및 서비스 > 사용자 인증 정보`에서 API 키 생성.
4. 사용 범위에 맞게 API 제한을 **YouTube Data API v3**로 설정. 데스크톱에 배포하는 API 키는 추출될 수 있으므로 공개 배포용 단일 키를 내장하지 마세요. 실서비스 배포 시 백엔드 프록시와 인증/요청 제한 사용을 검토하세요.
5. 앱의 `YouTube API Key` 입력란에 복사해서 입력합니다. Windows에서는 앱을 정상 종료하면 키가 사용자별 DPAPI로 보호되어 저장되고, 다음 실행 시 복원됩니다.

`videos.list` 및 `commentThreads.list`는 각각 요청 1회에 쿼터 1단위를 사용합니다. 영상당 1 + 댓글 페이지 수만큼 요청하며 쿼터는 프로젝트에 따라 제한됩니다.

## Windows 11 / Qt Creator 빌드 및 실행

1. **Qt Creator** 실행 후 `파일 > 파일 또는 프로젝트 열기`.
2. `YouTubeNumberExtractor.pro` 파일 열기.
3. Qt 6 MSVC 64-bit Kit 선택 (예: Qt 6.11.2 MSVC2022 64-bit).
4. Build 구성 후 `Ctrl+B`, `Ctrl+R`.
5. API 키를 입력하고 **`API 키 테스트`** 버튼으로 `videos.list` 호출 성공 여부부터 확인합니다.
6. URL 입력(기본 8개 예제 포함), API Key 입력, `품번 후보 조회` 클릭.
7. 표의 행을 선택해 해당 영상의 모든 후보를 확인합니다. `후보 댓글 열기`로 YouTube 원본을 열 수 있습니다.
8. 필요시 `결과 복사`, `CSV 저장`. **창을 닫으면 URL 목록과 API 키, 조회 페이지 수를 저장**하며 다음 시작에 복원합니다.

VS 개발자 명령 프롬프트에서 Qt 환경 설정이 되어 있다면:

```powershell
qmake6 YouTubeNumberExtractor.pro CONFIG+=release
nmake
```

Qt Windows 패키지는 `qmake.exe`로 설치되는 경우가 있으므로 해당 Qt Kit의 qmake 경로를 직접 사용해도 됩니다. MSVC 빌드에는 해당 버전 Visual Studio Build Tools가 필요합니다. **실행 EXE 배포 시** 빌드한 Qt 버전의 `windeployqt.exe`로 Qt DLL 등을 배포해야 합니다.

## OneJAV .torrent 일괄 저장

### Windows에서 Chrome 보안 DNS 사용

- **다른 PC에는 Google Chrome만 설치하면 됩니다.** `Chrome - 보안 DNS.lnk`나 기존 Chrome 프로필을 복사할 필요가 없습니다. 앱이 Windows의 시스템 및 사용자별 기본 설치 위치(`ProgramW6432`, `ProgramFiles`, `ProgramFiles(x86)`, `LOCALAPPDATA` 아래 `Google\Chrome\Application\chrome.exe`)를 확인합니다.
- 일괄 저장 확인 창에서 **Chrome 보안 DNS(Cloudflare) 사용**이 기본으로 선택됩니다. 임시 프로필에만 Cloudflare DNS over HTTPS(`https://cloudflare-dns.com/dns-query`)를 설정합니다. 기존 Chrome 설정이나 로그인 쿠키를 읽거나 변경하지 않으며, Chrome을 미리 종료할 필요가 없습니다.
- **새 Chrome 창에서 OneJAV 첫 화면이 정상적으로 열리는지 확인한 다음 프로그램으로 돌아와 `확인`**을 누릅니다. 접근이 거부되면 `취소`하세요. 검색과 `.torrent` 요청을 같은 임시 Chrome에서 처리하며, 완료 또는 중단 시 임시 창은 닫힙니다.
- 선택을 해제하면 Qt로 직접 연결합니다. Chrome을 찾지 못한 경우에는 직접 연결한다는 안내를 확인한 뒤 진행할 수 있습니다. Chrome 사용을 선택한 후 설정 또는 실행에 실패하면 Qt로 자동 전환하지 않고 오류를 알립니다.

### 저장 절차

1. 조회가 끝나고 품번 후보가 하나 이상 있으면 `OneJAV .torrent 일괄 저장` 버튼이 활성화됩니다. 행을 선택할 필요는 없습니다.
2. 버튼을 누르고 저장 위치와 전송 범위를 확인합니다. 표의 대표 후보뿐 아니라 **모든 영상의 상세 목록에 있는 모든 품번 후보**를 순서대로 검색합니다. 끝의 `_`는 검색할 때만 제거하며, 중복 번호와 이미 다운로드 폴더에 `<숫자>.torrent`가 있는 번호는 다시 요청하지 않습니다.
3. 정확히 일치하는 다운로드 링크가 한 개면 자동 저장하고, 여러 개면 목록에서 직접 선택합니다. 선택창의 `취소`는 해당 품번만 건너뛰고, 메인 창의 `중단`은 남은 작업을 중단합니다. 완료 창의 상세 정보에서 품번별 결과를 확인할 수 있습니다.

추출 결과 중 검색할 번호만 OneJAV에 보내며 YouTube API 키, URL, 댓글은 보내지 않습니다. 공개 웹 페이지의 링크 형식에 의존하므로 사이트 변경이나 접근 제한으로 검색이 실패할 수 있습니다. 일괄 요청 간격은 최소 2초이며, 품번당 최대 10페이지, 응답당 8 MiB로 제한합니다. HTTP 403(접근 거부) 또는 HTTP 429(요청 제한)가 반환되면 일괄 작업을 중단합니다.

다운로드 권한이 있는 자료에만 사용하세요. `.torrent` 메타데이터만 저장하며, 토렌트 클라이언트를 실행하거나 원본 영상을 받지 않습니다.

## CSV 출력

`번호, 영상 URL, 영상 제목, Video ID, 품번, 상태, 품번 출처, 댓글 수, 조회 페이지, 일부 조회, 오류` 열을 출력합니다. 표, 클립보드, CSV의 품번은 영상별 **대표 후보**입니다. CSV는 Windows Excel을 위한 UTF-8 BOM으로 저장됩니다. 수식 인젝션에 취약할 수 있는 문자로 시작하는 텍스트에 대해 안전 접두를 추가합니다.

## 제한과 오류 처리

- 비공개/삭제 영상, 댓글 비활성화, API 키/쿼터 문제는 오류 상태로 표시됩니다.
- `maxCommentPages`가 작으면 고정 댓글로 보이는 후보가 검색되지 않을 수 있습니다.
- `order=relevance`는 유튜브 페이지의 정확한 고정/정렬 규칙과 동일하지 않습니다.
- API 제공 속성만 사용해 업로더 댓글 여부를 추정합니다. 댓글 작성자가 업로더라 해도 반드시 고정 댓글은 아닙니다.
- 댓글 **대댓글은 조회하지 않습니다.** 보통 고정 댓글은 최상위 댓글이므로 초기 구현의 범위에서 제외했습니다.
- 품번 규칙은 `src/CommentAnalyzer.cpp`의 `codeRegex`로 변경할 수 있습니다.
- 이 앱은 사용자에게 제공하는 클라이언트 API 키를 보호할 수 없습니다. 사용자 본인의 키로 제한해서 사용하거나 운영 서버를 별도로 두세요.

## 프로젝트 구조

```text
YouTubeNumberExtractor/
├─ YouTubeNumberExtractor.pro
├─ main.cpp
├─ src/
│  ├─ MainWindow.h/.cpp         # Qt Widgets UI, 배치 관리, CSV, 종료 시 설정 저장
│  ├─ AppSettings.h/.cpp        # QSettings INI 저장, Windows DPAPI 암호화
│  ├─ YouTubeApiClient.h/.cpp   # 공식 API 비동기 호출, 페이지네이션
│  ├─ OneJavDownloader.h/.cpp   # 모든 품번 후보 일괄 검색 및 .torrent 저장
│  ├─ ChromeDnsClient.h/.cpp    # Windows Chrome 자동 탐색 및 임시 프로필의 보안 DNS 요청
│  ├─ CommentAnalyzer.h/.cpp    # 품번 후보 추출
│  ├─ VideoUrlParser.h/.cpp     # URL 검증, Video ID 추출
│  └─ Models.h                  # 결과/후보 데이터 모델
├─ tests/
│  ├─ CoreTests.pro
│  └─ CoreTests.cpp             # URL/후보 추출, 설정, OneJAV 모의 응답 Qt Test
└─ .github/workflows/qt-ci.yml # Ubuntu 빌드/테스트 CI 예제
```

테스트 빌드:

```bash
mkdir -p tests/build
cd tests/build
qmake6 ../CoreTests.pro
make -j2
./CoreTests
```

Windows에서는 Chrome 미설치 및 사용자별 설치 환경을 모의 검증합니다. Chrome이 설치되어 있으면 바로가기 없이 실제 Chrome 창과 로컬 테스트 서버로 확인 대기, 검색, `.torrent` 일괄 저장, 크기 제한과 접근 거부 처리를 검증합니다. 이 테스트는 OneJAV에 요청하지 않습니다.

## 참조 문서

- https://developers.google.com/youtube/v3/docs/videos/list
- https://developers.google.com/youtube/v3/docs/commentThreads/list
- https://developers.google.com/youtube/v3/docs/commentThreads
- https://developers.google.com/youtube/v3/docs/comments
- https://doc.qt.io/qt-6/qnetworkaccessmanager.html

## PowerShell은 성공하지만 Qt에서 `API key not valid` 오류가 날 때

1. Qt 프로그램의 API 키 입력칸은 **키 문자열만** 넣습니다. `key=`, `id=`, 따옴표, URL을 넣지 않습니다.
2. `API 키 테스트` 버튼을 누릅니다. 이것은 실제 추출과 동일한 `getJson()` 경로로 `videos.list`를 요청합니다.
3. Qt의 **입력 길이**와 **SHA-256 지문 앞 12자리**가 PowerShell의 `$key`와 동일한지 확인합니다.
4. 테스트 성공 후 `품번 후보 조회`를 누릅니다. 댓글 조회의 403은 영상 조회 성공과 별개의 문제일 수 있습니다.

PowerShell 5.1에서도 동작하는 안전한 지문 확인 코드 (API 키 원문을 출력하지 않음):

```powershell
$key = (Read-Host "YouTube API Key").Trim()
$sha = [System.Security.Cryptography.SHA256]::Create()
try {
    $bytes = $sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($key))
    $hash = (-join ($bytes | ForEach-Object { $_.ToString('x2') }))
    "Length=$($key.Length); SHA256Prefix=$($hash.Substring(0,12))"
} finally { $sha.Dispose() }
```

> 키를 로그/이슈/채팅에 공유하지 마세요. 이미 외부에 노출된 키는 Google Cloud에서 새로 발급한 뒤 기존 키를 삭제하세요.

## 이 버전의 추가 사항 (v1.1 진단 빌드)

- `API 키 테스트` 버튼 추가: 동일한 Qt 네트워크 요청 빌더로 `videos.list` 호출
- 입력 키 길이, SHA-256 지문 12자리, 일반적인 Google API 키 형식 진단
- 오류에 HTTP 상태 및 Google `reason`을 함께 표시 (키와 URL은 출력하지 않음)
- v1.2부터 API 키를 Windows DPAPI로 암호화해 QSettings INI에 저장하도록 변경


## 설정 자동 저장 및 복원 (v1.2)

- 앱을 **정상적으로 닫을 때** `MainWindow::closeEvent()`에서 `AppSettings::save()`를 호출합니다.
- 앱을 켤 때 `AppSettings::load()`로 URL 목록, 댓글 페이지 수, API 키를 자동 복원합니다.
- URL 목록과 댓글 페이지 수는 읽을 수 있는 일반 설정값이며, API 키는 **Windows 사용자 범위의 DPAPI(`CryptProtectData`)** 로 암호화됩니다.
- 설정 파일은 `QSettings(QSettings::IniFormat, QSettings::UserScope, "LocalTools", "YouTubeNumberExtractor")`가 지정하는 사용자별 INI 경로에 생성됩니다. 실제 경로는 Qt / Windows 환경에 따라 다를 수 있습니다.
- INI의 `security/apiKeyDpapi` 값은 Base64로 인코딩된 **암호문**입니다. Base64 자체가 보안을 제공하지는 않으며, 실제 보호는 DPAPI가 수행합니다.
- DPAPI로 보호된 키는 원칙적으로 **저장한 Windows 사용자 계정에서 복호화**합니다. 다른 PC 또는 계정으로 설정 파일만 복사하면 API 키 복원에 실패할 수 있으며, 이 경우 키를 재입력해야 합니다.
- Windows가 아닌 macOS/Linux에서는 URL과 페이지 수는 저장하지만, 시스템 보안 저장소 연동이 없으므로 **API 키를 저장하지 않습니다.** 종료 시 안내 메시지가 표시됩니다.
- Windows 사용자로 실행되는 다른 프로그램은 사용자 권한으로 DPAPI 복호화를 시도할 수 있으므로, 이 방식은 계정 내 악성코드에 대한 완전한 보호가 아닙니다.
- 강제 종료, 전원 차단에서는 `closeEvent`가 호출되지 않을 수 있어 마지막 변경 사항이 저장되지 않을 수 있습니다.
- API 키를 삭제하고 싶으면 입력창의 키를 지운 뒤 앱을 정상 종료하세요. 암호화된 설정값도 삭제됩니다.
- **이전에 채팅이나 저장소에 노출한 API 키는 교체**하세요. DPAPI는 이미 노출된 키를 무효화하지 못합니다.

### 동작 확인

1. Windows 앱 실행 → URL 변경, API 키 입력, 댓글 페이지 수 변경.
2. 창의 **X** 버튼으로 정상 종료.
3. 다시 실행 → 세 입력 항목이 자동으로 복원되는지 확인.
4. API 키 테스트 → Google API 연결 성공 확인.
5. API 키를 지우고 종료 → 다시 실행 시 API 키가 비어 있는지 확인.

### 테스트

`tests/CoreTests.cpp`에 QSettings round-trip, 빈 URL 목록 보존, 댓글 페이지 수 범위 제한, Windows DPAPI API 키 복원 테스트를 추가했습니다. Windows에서는 실행 가능한 Qt 6 개발 환경에서 빌드하고 실행해 확인하세요.
