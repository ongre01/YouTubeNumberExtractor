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
- `OneJAV .torrent 일괄 저장`: 모든 영상의 품번 후보를 중복 없이 검색해 시스템 다운로드 폴더에 메타데이터 파일을 원본 이름으로 저장 (Qt WebEngine이 있는 빌드는 내장 브라우저 방식이 기본, 작업별 `.txt` 로그)
- 일괄 저장 결과를 YouTube URL별 **받음 / 일부만 받음 / 실패** 목록으로 보여주고, 입력란에서 바로 삭제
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
- OneJAV 내장 브라우저 방식에는 Qt 6.6 이상의 **Qt WebEngine, Qt WebChannel, Qt Positioning** 필요 (Qt Maintenance Tool에서 설치, Windows는 MSVC 키트). 없거나 `CONFIG+=no_webengine`이면 이 방식만 빼고 빌드됩니다.
- OneJAV 반자동 저장에는 Windows와 Google Chrome 필요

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

Qt Windows 패키지는 `qmake.exe`로 설치되는 경우가 있으므로 해당 Qt Kit의 qmake 경로를 직접 사용해도 됩니다. MSVC 빌드에는 해당 버전 Visual Studio Build Tools가 필요합니다. **실행 EXE 배포 시** 빌드한 Qt 버전의 `windeployqt.exe`로 Qt DLL 등을 배포해야 합니다. 내장 브라우저가 포함된 배포 폴더는 `QtWebEngineProcess.exe`, `resources`, `translations`까지 약 340 MB입니다(Qt 6.11.2 실측). VS 개발자 명령 프롬프트에서 실행해야 Visual C++ 재배포 패키지도 함께 복사됩니다.

## Windows용 Chrome 보안 DNS 실행 스크립트

앱의 반자동 저장은 자체 임시 프로필을 쓰므로 이 스크립트가 필요하지 않습니다.

Google Chrome이 설치된 Windows 10/11 PC에 [Chrome - 보안 DNS.cmd](<./Chrome - 보안 DNS.cmd>) **한 파일만** 복사해 더블 클릭하세요. Windows 기본 제공 PowerShell을 사용하며, 기존 바로가기(`.lnk`), Qt 앱, 관리자 권한은 필요하지 않습니다.

- Chrome 설치 위치를 자동으로 찾고, `%LOCALAPPDATA%\Google\Chrome\User Data - Secure DNS` 전용 프로필로 `https://onejav.com/`을 새 창에 엽니다. 기존 바로가기의 전용 프로필이 있으면 그대로 사용합니다.
- 실행 시 전용 프로필의 `Local State`에서 보안 DNS를 확인하고, 설정이 없거나 다르면 **Cloudflare (1.1.1.1)**의 DNS over HTTPS 전용 모드(`secure`)로 설정합니다. 일반 Chrome 프로필이나 Windows DNS 설정은 변경하지 않습니다.
- 설정을 바꿔야 하는데 전용 Chrome이 실행 중이면 전용 창을 모두 닫고 다시 실행하세요. 설정이 이미 맞으면 창을 닫을 필요가 없습니다.

전용 창에서 `chrome://settings/security` → **보안 DNS 사용**으로 적용 상태를 확인할 수 있습니다. 조직 정책이나 자녀 보호 설정으로 보안 DNS가 제한될 수 있으며, Cloudflare에 연결할 수 없으면 일반 DNS로 전환하지 않아 사이트가 열리지 않을 수 있습니다.

## OneJAV .torrent 일괄 저장

조회 결과에 품번 후보가 있으면 `OneJAV .torrent 일괄 저장` 버튼을 누를 수 있습니다. 표의 대표 후보뿐 아니라 **모든 영상의 모든 품번 후보**를 중복 없이 처리합니다. 끝의 `_`는 빼고 검색합니다. 이미 받은 품번도 다시 받습니다.

파일은 **사이트가 주는 원본 이름** 그대로 저장합니다(예: `onejav.com_fc2ppv4994294.torrent`). 한 품번에 일치하는 파일이 여러 개면 **묻지 않고 모두 저장**합니다(내장 브라우저·Qt 자동).

- 이미 받았는지는 확인하지 않습니다. 다운로드 폴더에 같은 이름이 있으면 덮어쓰지 않고 `…_(2).torrent`, `…_(3).torrent`로 저장합니다.
- 다시 받지 않을 URL은 입력란에서 지운 뒤 **품번 후보 조회**부터 다시 하세요. 일괄 저장은 마지막 조회 결과를 쓰므로 입력란만 지워서는 대상이 바뀌지 않습니다.
- 파일 이름에 쓸 수 없는 문자(`\ / : * ? " < > |`, 제어 문자)는 `_`로 바꿉니다.
- 한 파일이 실패해도 나머지는 받습니다. 그 품번은 실패로 세고 결과 목록에 받은 개수를 적습니다. 다시 실행하면 그 품번의 파일을 모두 다시 받습니다.
- Chrome 반자동은 앱이 페이지를 읽지 않으므로 품번당 1개만 저장합니다. Chrome이 저장한 이름을 쓰되, Chrome이 겹친 이름에 붙이는 ` (1)`은 뗍니다.

확인창에서 저장 방식을 고르고 **Yes**를 누릅니다.

### 내장 브라우저 방식 (Qt WebEngine이 있는 빌드의 기본값)

1. 확인창에서 **내장 브라우저**를 고른 채 **Yes**를 누릅니다. 앱의 브라우저 창이 첫 품번을 검색합니다.
2. 사이트의 접속 확인(사람 확인) 화면이 나오면 직접 통과합니다. 앱은 확인란을 누르거나 우회하지 않습니다.
3. 품번이 일치하는 파일을 모두 저장하고 다음 품번으로 넘어갑니다. 없으면 건너뜁니다.
4. **건너뛰기**는 창에 표시된 품번만 넘깁니다. **중단**이나 창 닫기는 작업을 끝냅니다.

- 확인 화면은 같은 요청에서 11번까지 직접 통과할 수 있습니다. 12번째가 나오거나 HTTP 429(요청 제한)가 오면 작업 전체를 중단합니다.
- 60초 안에 끝나지 않는 등 실패한 요청은 아래 **실패한 요청 다시 시도**를 따릅니다.
- 사이트와 그 하위 도메인(`file.onejav.com` 등)으로의 넘김만 따라가고, 팝업·다른 사이트 이동·요청하지 않은 다운로드는 막습니다.
- 보안 DNS 전용 모드를 쓰고, 프로필은 디스크에 남기지 않으며 임시 폴더는 작업이 끝나면 지웁니다.
- 2026-12-31에 실제 사이트에서 검색 3건과 파일 1건 저장을 확인했습니다(Qt 6.11.2). 사이트의 확인 정책이나 페이지 구조가 바뀌면 실패할 수 있습니다.

### Chrome 반자동 방식

1. 확인창에서 **Chrome 반자동**을 고르고 **Yes**를 누릅니다. 임시 프로필의 Chrome(보안 DNS)이 첫 품번의 검색 결과를 엽니다.
2. 사이트의 접속 확인 화면이 나오면 통과할 때까지 기다리고, 확인란이 있으면 직접 누릅니다.
3. 원하는 항목의 **Download**를 누릅니다. 앱이 파일을 확인해 원본 이름으로 저장하고 다음 품번을 새 탭으로 엽니다.
4. 결과가 없으면 앱의 작은 창에서 **건너뛰기**를 누릅니다. Chrome을 닫았으면 **다시 열기**, 전체를 멈추려면 **중단**을 누릅니다.

- 받은 파일이 `.torrent`가 아니면 지우고 다시 받도록 알립니다. 파일 이름이나 토렌트 이름의 7~8자리 번호가 지금 품번과 다르면, **이 파일로 저장**을 눌러야 저장합니다. 번호가 전혀 없는 파일은 지금 품번으로 바로 저장합니다.
- 이 Chrome은 원격 디버깅(CDP)을 쓰지 않습니다. 원격 제어 중인 Chrome은 사이트의 접속 확인을 통과하지 못했기 때문입니다(2026-12-31 시험). 앱은 페이지를 읽거나 클릭하지 않고, 내려받은 파일만 읽습니다.
- 작업이 끝나면 Chrome을 닫고 임시 프로필을 지웁니다. 이 창에서 받은 다른 파일도 함께 삭제되므로 다른 파일은 받지 마세요.
- 조직 정책으로 Chrome 다운로드 폴더가 고정된 PC에서는 파일을 감지하지 못합니다.
- 앱이 비정상 종료되면 Chrome 창과 임시 프로필(`%TEMP%\OneJav-Chrome-*`)이 남을 수 있습니다.

### Qt 자동 방식

확인창에서 **Qt 자동**을 고르면 창 없이 앱이 직접 요청합니다(WebEngine과 Chrome이 없으면 이 방식만 있습니다). 정확히 일치하는 파일을 모두 저장합니다. 품번당 최대 10페이지, 응답당 8 MiB로 제한하고 HTTP 429(요청 제한)에서는 일괄 작업을 중단합니다. 사이트의 접속 확인이나 망의 연결 차단 때문에 실패할 수 있습니다.

### 실패한 요청 다시 시도

내장 브라우저와 Qt 자동은 검색 페이지나 `.torrent` 요청이 실패하면 **60초 쉬고 최대 10번** 다시 보냅니다. 10번 모두 실패하면 그 파일이나 품번만 실패로 남기고 다음으로 넘어갑니다.

- **다시 시도**: 시간 초과(내장 브라우저 60초, Qt 자동 20초), 연결 실패, HTTP 5xx, 다운로드 중단, `.torrent`가 아닌 응답, 엔진 화면 프로세스 종료
- **바로 실패**: 401·403(사이트 차단), 404 등 그 밖의 4xx, 페이지 형식 변경, 검색 10페이지 초과, 8 MiB 초과, 저장 실패
- **전체 중단**: HTTP 429(요청 제한)
- 횟수는 검색 페이지와 파일마다 따로 셉니다.
- 쉬는 동안 실패 사유와 몇 번째 다시 시도인지 표시합니다. **중단**(내장 브라우저는 **건너뛰기**도)은 기다리지 않고 바로 동작합니다.
- 네트워크가 계속 끊겨 있으면 요청 하나에 10~21분이 걸립니다. 이때는 **중단**을 누르세요.
- Chrome 반자동은 직접 내려받으므로 해당하지 않습니다.

### 결과 목록과 URL 지우기

작업이 끝나거나 중단하면 결과 창이 열립니다. 창을 닫았으면 **OneJAV 결과** 버튼으로 다시 엽니다. 새로 조회하거나 일괄 저장을 다시 시작하면 이전 결과는 지워집니다.

- **받음**: 모든 후보 품번의 파일을 저장한 URL
- **일부만 받음**: 파일을 1개 이상 받았지만 링크 없음·실패·건너뜀·중단이 섞인 URL
- **실패**: 받은 파일이 없는 URL(후보 없음, YouTube 조회 오류, 잘못된 URL 포함)

**받은 URL 모두 지우기**는 받음 목록의 URL을 입력란에서 지웁니다. 나머지 두 목록은 행을 골라 **선택한 URL 지우기**를 누릅니다. 같은 영상을 가리키는 줄은 주소 형식이 달라도 함께 지우며, 입력란에서 `Ctrl+Z`로 되돌릴 수 있습니다. 각 목록은 다시 시도해 볼 만한 URL(실패·건너뜀·중단)이 위에 옵니다.

### 로그

작업마다 `%LOCALAPPDATA%\LocalTools\YouTubeNumberExtractor\logs\onejav-날짜-시각.txt`를 만들고 최근 20개를 남깁니다. 완료창의 **로그 열기**로 확인합니다.

- 기록: 품번, 연 주소, 받은 파일 이름과 크기, 저장 결과, 중단 사유, 앱·Qt·Chrome 버전, 다시 시도할 때마다 실패 사유와 몇 번째인지
- 내장 브라우저 방식은 추가로 WebEngine·Chromium 버전, User-Agent, 보안 DNS, 접속 점검 결과(TLS, 암호화 SNI), 이동마다 HTTP 상태·걸린 시간·응답 헤더, 넘김 주소, 접속 확인 횟수와 통과 시간, 검색 결과 링크 수, 화면 스크립트 오류를 적습니다.
- 실패한 품번에는 분류를 붙이고 마지막에 분류별 건수를 적습니다: 연결 실패, 접속 확인 반복, 사이트 차단, 요청 제한, 페이지 형식 변경, 검색 범위 초과, 다운로드 실패, 저장 실패, 엔진 오류
- 기록하지 않음: API 키, 쿠키, IP 주소, 접속 확인 토큰(`__cf_chl_`), 페이지 본문, YouTube URL과 댓글. 사용자 폴더 경로는 `%USERPROFILE%`로 바꿔 적습니다.
- 반자동 방식에서는 앱이 페이지를 읽지 않으므로 Chrome 화면의 오류(HTTP 상태, 접속 확인 실패 등)는 남지 않습니다.

앱이 OneJAV에 보내는 검색어는 번호뿐이며 요청 간격은 최소 2초입니다. 내장 브라우저와 Chrome 방식은 일반 브라우저처럼 사이트의 스크립트와 광고도 불러옵니다. 내장 브라우저 방식은 작업을 시작할 때 `https://crypto.cloudflare.com/cdn-cgi/trace`를 한 번 열어 연결 암호화 상태를 기록합니다. 검색 주소(`/search/<번호>`)나 페이지 구조가 바뀌면 실패할 수 있습니다. 다운로드 권한이 있는 자료에만 사용하세요. `.torrent` 메타데이터만 저장하며, 토렌트 클라이언트를 실행하거나 원본 영상을 받지 않습니다.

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
│  ├─ TorrentReport.h/.cpp      # 저장 결과를 URL별 목록으로 분류, 입력란 URL 줄 삭제
│  ├─ ChromeWindow.h/.cpp       # 임시 프로필 Chrome 실행·종료 (반자동 저장)
│  ├─ PageLoader.h              # 한 번에 한 주소를 불러오는 인터페이스, 실패 분류
│  ├─ WebEngineLoader.h/.cpp    # 내장 브라우저 창, 접속 확인 대기, 파일 받기
│  ├─ RunLog.h/.cpp             # 작업별 .txt 로그
│  ├─ CommentAnalyzer.h/.cpp    # 품번 후보 추출
│  ├─ VideoUrlParser.h/.cpp     # URL 검증, Video ID 추출
│  └─ Models.h                  # 결과/후보 데이터 모델
├─ tests/
│  ├─ CoreTests.pro
│  ├─ CoreTests.cpp             # URL/후보 추출, 설정, OneJAV 저장 Qt Test
│  ├─ WebEngineTests.pro
│  └─ WebEngineTests.cpp        # 내장 브라우저를 PC 안의 시험 서버로 확인
├─ app.manifest                 # Windows 10/11 지원 선언 (내장 브라우저용)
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

Windows에 Chrome이 있으면 `realChromeSavesItsOwnDownloads`가 실제 Chrome을 화면 밖에 띄워 PC 안의 시험 서버에서 저장까지 확인합니다. 그 밖의 환경에서는 건너뜁니다.

내장 브라우저 테스트는 Qt WebEngine이 있는 환경에서 따로 빌드합니다. `tests/build/webengine` 폴더에서 `qmake ../../WebEngineTests.pro`로 구성해 빌드한 뒤 `WebEngineTests.exe`를 실행합니다. 창은 화면 밖에 띄우고 PC 안의 시험 서버에만 접속합니다.

실제 사이트가 열리는지 다시 확인하려면 품번 3개 이상을 지정해 실행합니다. 화면에 창이 뜨며 접속 확인은 직접 통과해야 합니다. 받은 파일은 임시 폴더에서 검사한 뒤 지우고, 판정은 앱과 같은 로그 폴더에 남습니다.

```powershell
$env:ONEJAV_CHECK_NUMBERS = "번호1,번호2,번호3"
$env:QTEST_FUNCTION_TIMEOUT = "3600000"
.\WebEngineTests.exe realSiteConnectionCheck
```

## 참조 문서

- https://developers.google.com/youtube/v3/docs/videos/list
- https://developers.google.com/youtube/v3/docs/commentThreads/list
- https://developers.google.com/youtube/v3/docs/commentThreads
- https://developers.google.com/youtube/v3/docs/comments
- https://doc.qt.io/qt-6/qnetworkaccessmanager.html
- https://doc.qt.io/qt-6/qwebenginepage.html
- https://doc.qt.io/qt-6/qtwebengine-platform-notes.html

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
