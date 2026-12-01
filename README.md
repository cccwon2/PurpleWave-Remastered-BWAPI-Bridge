# PurpleWave Remastered BWAPI Bridge

StarCraft: Remastered에서 BWAPI 4.4 봇(PurpleWave, Stardust, BananaBrain 등 Java/Native 봇)을 구동하기 위한 단독 완결형 네이티브 브리지·런처·관제 도구 저장소입니다.

네이티브 C++ 브리지(`native/` → `pluto-scr.dll`), 원클릭 런처(`scripts/`), GUI·웹 허브·HUD 오버레이·리플레이 분석·리그전·릴리스 도구(`tools/`), 그리고 읽기 전용 연결 진단 Probe가 모두 이 저장소에 통합되어 있습니다. 과거 초기 연동의 출발점이었던 [Pluto-Remastered-v2](https://github.com/cccwon2/Pluto-Remastered-v2) 저장소와 분리되어 단독으로 빌드·실행·배포할 수 있습니다.

> **`pluto-scr.dll` 이름의 유래**: 이 네이티브 브리지는 원래 StarCraft: Remastered에서 Pluto 봇을 구동하기 위해 만든 [Pluto-Remastered-v2](https://github.com/cccwon2/Pluto-Remastered-v2)의 브리지를 출발점으로 삼아 이 저장소에 통합·확장한 것입니다. 현재는 Pluto 전용이 아니라 PurpleWave·Stardust·BananaBrain 등 범용 BWAPI 4.4 봇을 지원하는 JBWAPI 서버 브리지로 동작하지만, 기존 인젝터·런처·도구 스위트와의 호환성을 유지하기 위해 산출물 파일명(`pluto-scr.dll`)을 그대로 사용하고 있습니다.

## 1. 구조와 현재 상태

### 구성 요소

```text
PurpleWave / Stardust / BananaBrain / 임의 BWAPI 4.4 봇 / 연결 진단 Probe
              │ JBWAPI / BWAPI 4.4 IPC
              ▼
내장 네이티브 브리지 (native/ → pluto-scr.dll)
              │
              ▼
StarCraft: Remastered
```

위 그림은 구성 관계를 나타냅니다. Probe와 BWAPI 봇은 서로 다른 역할의 클라이언트이며, 동시 실행 지침이 아닙니다.

| 구성 요소 | 역할 |
|---|---|
| BWAPI 4.4 봇 (PurpleWave, Stardust, BananaBrain 등) | 전략 판단 및 생산·채집·건설·이동·전투 명령 |
| 내장 네이티브 브리지 (`native/`) | Remastered 측 게임 데이터 제공 및 명령 전달 (`pluto-scr.dll`) |
| 런처·벤치마크 (`scripts/`) | 브리지 빌드, 봇 원클릭 실행, 매치 리포트, 연속 대전 |
| 운영 도구 스위트 (`tools/`) | 데스크톱 GUI, 통합 웹 허브, HUD 오버레이, 리플레이 분석, 리그전, 릴리스 패키징 |
| 연결 진단 Probe (`src/`) | 읽기 전용 연결·데이터 수신 진단 |

### 저장소 구조 요약

| 영역 | 상태 |
|---|---|
| 네이티브 브리지 (`native/`) | 이 저장소에 통합 완료 (`Build-NativeBridge.ps1`으로 Win32 `pluto-scr.dll` 단독 빌드 및 CTest 검증, 플랫폼 독립 헤더 단독 include CTest 포함 총 39개 CTest) |
| 범용 봇 런처 (`scripts/`) | Java JAR / Native EXE 봇 원클릭 실행, 매치 리포트, 연속 대전 지원 |
| 운영 도구 스위트 (`tools/`) | GUI, 통합 허브, 대시보드, HUD 오버레이, 리플레이 분석, 리포트 사이트, 프리셋, 진단, 리그전, 릴리스 패키징 |
| 과거 인계 기록 (`docs/`) | 초기 [Pluto-Remastered-v2](https://github.com/cccwon2/Pluto-Remastered-v2) 연동 및 2026-11-17 인계 시점의 조사·검증 기록 보존 |

### 네이티브 브리지 전투·명령·연속 경기 처리 상태

- **지원 검증 봇**: PurpleWave (Java JAR, 1바이트 파이프), Stardust / BananaBrain (Native DLL/EXE, 4바이트 파이프 자동 감지)
- **전투 상태 반영**:
  - `isUnderAttack()` (`recentlyAttacked`): HP/실드 감소 및 SCR 이벤트 타이머 기반 지원
  - `isAttackFrame()`: SC:R 1.23.10.13515 라이브 덤프로 검증된 `CSprite::mainGraphic` (`0x1C`) → `CImage::anim` (`0x16`, `GndAttkInit`/`GndAttkRpt`/`AirAttkInit`/`AirAttkRpt`) 기반 판정 지원 (`PLUTO_DIAG_ISATTACKFRAME=1` 진단 덤프 옵션 유지)
  - `bullets` (`Broodwar->getBullets()`): `GameData::bullets[100]`를 매 프레임 100-slot `CBullet` 풀에서 직접 스캔해 채움. `first_free_bullet` (`0x00b94a4c`) free-list로 경기당 1회 `pool_base`를 확정(`free_count == 100` 또는 `(pool_max - pool_min) == 99 * 0x70`, `(node - pool_min) % 0x70 == 0`)한 뒤, 100-slot(11,200바이트) 일괄 SEH 복사(실패 시 슬롯별 fallback)로 읽어 user-ptr `sprite`·`exists != 0`·`player < 12`인 활성 슬롯만 채움(리매치 시 캐시 리셋, 클래식 `0x70` 레이아웃: 방향 `0x21`, 속도 `0x38`/`0x3C`, `source`/`target` 유닛 ID 매핑, `PLUTO_DIAG_BULLETS=1` 진단 옵션은 미설정 시 no-op).
- **명령 필터링 분리**:
  - 전투 마이크로(`Attack_*`, `Move`, `Right_Click_*`, `Stop`, `Hold_Position`, `Patrol`), 일꾼 채집/반납(`Gather`, `Return_Cargo`), 건설(`Build`, `Build_Addon`) 명령은 짧은 윈도우(`hot=2 / dedup=6`)와 타입·타겟 변경 시 즉시 통과 규칙을 적용합니다.
  - 유휴 일꾼(`isIdle`)에 대한 `Gather` / `Return_Cargo` / `Right_Click_*` 재시도는 `dedup` / `hot_rate_limit`을 우회해 건물 소환·자원 전환 직후 멈춤 현상을 방지합니다.
  - 기타 반복 명령에는 기본 윈도우(`hot=24 / dedup=48`)를 유지합니다.
- **연속 경기(리매치) 안정화**:
  - 경기 종료 후 메뉴 틱에서 새 클라이언트 파이프 연결과 핸드셰이크(`menu_frame_done`)를 즉시 수락해 다음 경기가 `frame=0`부터 `connected=true`로 시작됩니다.
  - 인게임 지연 연결(`frame > 0`) 시에도 1회차 핸드셰이크 → 2회차 `MatchStart`/유닛 재발행 + 30초 `onStart()` 대기로 안전하게 복구됩니다.
- **`bridge.log` 기본 로깅 경량화 (`log_verbosity=0`)**:
  - 기본 요약 모드(`log_verbosity=0`)에서는 매 프레임 `jbwapi_client_commands_apply`를 생략하고, `jbwapi_unit_commands_result`를 24프레임(약 1초) 주기 누적 합계 + 거절(`rejected`/`unsupported`) 및 경기 종료 시 즉시 flush로 출력해 디스크 I/O와 로그 용량을 약 80% 절감합니다 (`Export-MatchReport.ps1` 합계 정합성 유지, `log_verbosity >= 1`에서는 기존 매 프레임 출력).
- **알려진 제한 사항**:
  - `bullets` `pool_base`는 `0x00b94a4c` free-list에서 경기당 1회 캐시합니다. `free_count == 100`이거나 full-span(`(pool_max - pool_min) == 99 * 0x70`)이 아니면 캐시되기 전까지 배열은 비어 있습니다.

### SC:R 1.23.10.13515 주요 봇 실전 검증 요약

| 봇 | 프로토콜 | 실전 검증 경기 | 명령·운영 특징 (로그 실측) | 검증 결과 |
|---|---|---|---|---|
| **Stardust** | C++ (4바이트) | 4연속 리매치 및 18분 PvP 장기전 (`frame 25,800+`) | 130,648+ 패킷 (`ingress ~150~200/초`), 단단한 기본기·정석 매크로 운영형 | `rejected=0`, `unsupported=0`, `bullets` 정상 |
| **PurpleWave** | Java (1바이트) | 6연속 리매치 (~57.4분 / 81,948 frames, 최장 Match 6 `frame 52,772` / ~36.9분) 및 7회차 재연결 | 합산 707,930 패킷 (`ingress` 626,736; encoded 368,090 / 58.7%; deduped 258,510; rate-limited 136; 최장전 634,762 패킷·`ingress` 546,364 / encoded 60.4% / deduped 216,368 / rate-limited 131), `translate_rejects=0` / `sentinel_filtered=0` / frame drop 0 (`delta:1`, 3,429 ticks) / timeout·exception 0, 고빈도 마이크로·다양한 빌드 | `rejected=0`, `unsupported=0`, `bullets_pool_resolved`(`free_count:100`)+`active_seen` 5/5 정상(Match 5는 `frame 13` 종료) |
| **BananaBrain** | C++ (4바이트) | 4연속 리매치 및 16.4분 PvT 장기전 (`frame 23,571`) | 합산 96,518 패킷 (피크 `ingress 433/초`), 평상시 절제된 명령·교전 시 집중 급증하는 실속형 | `rejected=0`, `unsupported=0`, `bullets` 정상 |

PurpleWave 최종 6연속 실측은 PR #70–#73 및 #75(`bridge.cpp` log null-guards / SHM clamp / ExceptionInformation) harden 이후 브리지 기준이며, Linux 오프라인 CTest 39/39입니다.

## 2. PurpleWave AI 및 BWAPI 봇 연결

전체 AI 실행 경로 배경은 [PurpleWave AI 명령 경로](docs/purplewave-ai-command-path.md)를 참고하세요.

### 로컬 네이티브 브리지 재빌드 (Windows)

`git pull` → `Build-NativeBridge.ps1` → `Start-PurpleWaveRemaster.ps1` → `bridge.log` 확인. Java Probe는 건드리지 않습니다. cmake가 PATH에 없어도 VS 번들 또는 `C:\Program Files\CMake\bin\cmake.exe`를 찾습니다.

```powershell
git pull
pwsh -NoProfile -File scripts\Build-NativeBridge.ps1
pwsh -NoProfile -File scripts\Start-PurpleWaveRemaster.ps1 -Force
Get-Content .\native\build-win32\Release\bridge.log -Tail 40
```

상세: [로컬 네이티브 재빌드](docs/local-native-rebuild.md). 산출물: `native\build-win32\Release\pluto-scr.dll`. `bridge.log`는 DLL과 같은 폴더에 기록됩니다.

### 원클릭 Remaster 실행 (Windows)

범용 런처는 `scripts/Start-RemasterBot.ps1`입니다. BWAPI 4.4 클라이언트라면 **Java JAR**(`-BotType JavaJar`) 또는 **네이티브 EXE**(`-BotType NativeExe`)로 SCR 확인·자동 시작(`StarCraft.exe -launch`), 네이티브 브리지 attach, 봇 기동, 경기 종료 시 리포트를 이어서 수행합니다. Battle.net 런처는 사용하지 않습니다.

```powershell
# PurpleWave (호환 래퍼 — 내부에서 Start-RemasterBot -BotType JavaJar 호출)
pwsh -NoProfile -File scripts\Start-PurpleWaveRemaster.ps1 -Force

# 임의의 Java BWAPI 봇
pwsh -NoProfile -File scripts\Start-RemasterBot.ps1 -BotType JavaJar `
  -JarPath 'C:\Bots\Monster\Monster.jar' -Force

# 네이티브 BWAPI 봇 (Stardust / BananaBrain / krasi0 등)
pwsh -NoProfile -File scripts\Start-RemasterBot.ps1 -BotType NativeExe `
  -ExePath 'C:\Bots\Stardust\Stardust.exe' -Force
```

`Start-PurpleWaveRemaster.ps1`은 호환 래퍼입니다. `scripts/Run-Remaster.ps1`(또는 `docs/purplewave-remaster/Run-Remaster.ps1`)을 `PurpleWaveDir\scripts\`로 **자동 동기화**하므로 수동 `Copy-Item`이 필요 없습니다.

기본값: `GameWorkingDirectory=C:\Program Files (x86)\StarCraft\x86`, PurpleWave 래퍼의 `PurpleWaveDir=C:\Games\PurpleWave`, `BridgeDir=native\build-win32\Release`(없으면 저장소에서 최신 `pluto-scr.dll` 검색). SCR을 띄운 뒤(또는 이미 실행 중이면) `StarCraft.exe` + `MainWindowHandle -ne 0`이 될 때까지 대기한 다음 `-AutoAttachDelaySeconds`(기본 8초) 후 자동 attach합니다. Enter는 필요 없습니다. 예전처럼 메뉴에서 Enter를 누르려면 `-WaitForEnter`. 남은 클라이언트 프로세스(`java` 또는 EXE 이름)는 `-Force`로 종료하고, 없으면 경고 후 종료합니다. `-SkipAttach`는 브리지 생략(테스트·수동 attach 후).

### 매치 리포트

봇이 종료될 때마다(리매치 루프 포함) `scripts/Export-MatchReport.ps1`이 `bridge.log`를 파싱해 다음을 갱신합니다.

- `reports/match_<timestamp>.md` — 봇 이름, 시간, 승패(알 수 있으면), bridge APM 추정, top opcodes, dedup/rate-limit 비율
- `reports/history.csv` — 동일 요약의 append-only 이력

수동 실행:

```powershell
pwsh -NoProfile -File scripts\Export-MatchReport.ps1 `
  -BridgeLog .\native\build-win32\Release\bridge.log `
  -BotName PurpleWave
```

`-SkipMatchReport`로 런처 자동 리포트를 끌 수 있습니다.

### 매치 시리즈 (벤치마크)

`scripts/Run-MatchSeries.ps1`은 기본 시나리오 **PurpleWave (Protoss) vs Computer (Terran)** 으로 N경기를 연속 실행합니다. 경기마다 `Start-RemasterBot.ps1`(`-SingleMatch`) → `Export-MatchReport.ps1`을 호출하고, 크래시/타임아웃 시 클라이언트 프로세스를 정리한 뒤 다음 경기로 이어갑니다. 종료·Ctrl+C 시 `reports/series_<timestamp>.md` + `.json`에 W/L/incomplete, 평균 시간, 평균/최대 bridge APM, 평균 dedup 비율, 경기별 표를 남깁니다.

```powershell
# 기본 5경기, MaxGameMinutes=45
pwsh -NoProfile -File scripts\Run-MatchSeries.ps1 -Force

# 시리즈 이름·경기 수 지정
pwsh -NoProfile -File scripts\Run-MatchSeries.ps1 -Games 5 -SeriesName 'pw-vs-terran' -Force

# 오프라인 집계 (SCR 없이 fixture bridge.log)
pwsh -NoProfile -File scripts\Run-MatchSeries.ps1 -WhatIf -Games 2 -SeriesName mock-series `
  -MockBridgeLogs 'src\test\powershell\fixtures\sample-bridge.log.txt;src\test\powershell\fixtures\sample-bridge-loss.log.txt'
```

### 도구 스위트 (`tools/`)

GUI 컨트롤 패널, 통합 웹 허브, 인게임 HUD 오버레이, 리플레이 분석기, 리그전 엔진, 릴리스 패키징까지 전체 운영 도구가 `tools/` 아래 모듈별로 분리되어 있습니다.

```powershell
# 1. 데스크톱 GUI 컨트롤 패널 (데모 모드로 먼저 화면 확인)
pwsh -File .\tools\gui\Start-Gui.ps1 -Demo

# 2. 실전 GUI 실행
pwsh -File .\tools\gui\Start-Gui.ps1

# 3. 통합 오퍼레이션 허브 (웹 대시보드 + 리포트 + 진단 + 리그 원스톱)
pwsh -File .\tools\hub\Start-Hub.ps1
```

| 폴더 | 역할 | 주요 진입점 |
|---|---|---|
| `tools/gui/` | Windows 데스크톱 GUI 컨트롤 패널 (실행·로그·`bridge.ini`·이력/진단 4개 탭) | `tools/gui/Start-Gui.ps1` |
| `tools/hub/` | 통합 오퍼레이션 웹 허브 (대시보드·리포트·진단·리그 통합 UI) | `tools/hub/Start-Hub.ps1` |
| `tools/dashboard/` | 실시간 웹 대시보드 (경보·`bridge.ini` 설정 API·라이브 이벤트 피드) | `tools/dashboard/Start-Dashboard.ps1` |
| `tools/overlay/` | 인게임 최상단 HUD 오버레이 (연결 상태·프레임·APM·스팸/경보 표시) | `tools/overlay/Start-Overlay.ps1` |
| `tools/replay-analyzer/` | `bridge.log` 리플레이 분석기 (스팸 탐지·매크로 스코어카드·배치/비교) | `tools/replay-analyzer/analyze_bridge_log.py` |
| `tools/report-site/` | 정적 HTML 종합 리포트 사이트 생성기 | `tools/report-site/build_site.py` |
| `tools/bot-presets/` | 멀티 봇 프리셋 러너 (`presets.json` 기반 Java/Native 실행) | `tools/bot-presets/Run-Preset.ps1` |
| `tools/diagnostics/` | 환경 점검 및 이슈 리포트용 진단 번들 수집기 | `tools/diagnostics/Test-Doctor.ps1` |
| `tools/league/` | 멀티 봇 라운드로빈 리그전·Elo 랭킹 엔진 | `tools/league/Run-League.ps1` |
| `tools/release/` | Win32 릴리스 패키징 및 번들 검증 자동화 | `tools/release/Build-Release.ps1` |

- [로컬 네이티브 재빌드](docs/local-native-rebuild.md): pull → 빌드 → 원클릭 → `bridge.log`
- [Windows 실환경 가이드](docs/windows-real-env-guide.md): 환경 준비와 운영 체크리스트
- [호환성 감사](docs/compatibility-audit.md): 지원 범위와 제약 검토
- [브리지 후보 검토](docs/bridge-selection.md): 브리지 선택 배경
- [Probe 검증 기록](docs/first-probe-results.md): 연결 진단 결과

## 3. 연결 진단 도구 — Probe

Probe는 전체 연동을 점검하는 읽기 전용 도구입니다. 게임 데이터를 읽고 로그를 남기며, 이동·공격·채집·생산·건설 명령을 발행하거나 PurpleWave AI를 실행하지 않습니다. 게임 속도 변경 및 경기 자동 시작·종료도 수행하지 않습니다.

### 기준 버전과 요구 사항

- JBWAPI 고정 커밋: `d6003b0b3a6a27944c979fd8dbc6ec8e3c2c753f`. 실행 시 일치 여부를 확인합니다.
- JNA: PurpleWave 기준 `5.1.0`. JBWAPI POM의 `5.6.0`과 구분합니다.
- PowerShell 7 이상. 안전한 인수 전달에 `ProcessStartInfo.ArgumentList.Add`를 사용하며 Windows PowerShell 5.1은 해당 실행 환경으로 지원하지 않습니다.
- 실제 연결에는 JBWAPI 매핑·파이프와 클라이언트 버전 `10003`을 제공하는 Windows BWAPI 서버가 필요합니다.
- 게임 없는 Windows CI는 Java 8 x64 기준입니다. Remastered 환경의 Java 32·64비트 일반 호환성은 별도 검증 대상입니다.
- 임의 IPC 구조 도입, 고정 버전을 넘는 JBWAPI 업그레이드, 버전·해시 검사 우회 또는 후킹·인젝션 추가는 Probe의 범위가 아닙니다.

### 빌드

저장소 루트에서 실행합니다.

```powershell
git submodule update --init --recursive
pwsh -File scripts/Test-Environment.ps1
pwsh -File scripts/Build-Probe.ps1
```

Maven으로 직접 빌드할 수도 있습니다.

```bash
git submodule update --init --recursive
mvn verify
```

산출물: `target/connection-probe-0.1.0.jar`

### 실행

게임과 호환 브리지를 준비하고, 아래 예시 경로를 실제 설치 경로로 바꾸세요. 이 명령은 Probe만 실행합니다.

```powershell
pwsh -File scripts/Run-Probe.ps1 `
  -JavaPath "C:\Path\To\java.exe" `
  -GameWorkingDirectory "C:\Path\To\StarCraft" `
  -LogDirectory ".\logs" `
  -MatchStartWaitMs 60000 `
  -OverallRunTimeoutMs 0 `
  -StatusIntervalMs 1000
```

| 옵션 | 의미 |
|---|---|
| `JavaPath` | Java 실행 파일 |
| `GameWorkingDirectory` | 게임 작업 디렉터리 |
| `LogDirectory` | 로그 저장 디렉터리 |
| `MatchStartWaitMs` | 경기 시작 대기 제한(ms) |
| `OverallRunTimeoutMs` | 전체 실행 제한(ms), `0`은 비활성화 |
| `StatusIntervalMs` | 상태 기록 간격(ms) |

`ConnectTimeoutMs`는 `MatchStartWaitMs`의 호환 별칭입니다. 경기 시작 대기이지 IPC 연결 성공 확인이 아닙니다. 공개 JBWAPI에는 연결 콜백이 없습니다.

공백·한글 경로는 `ArgumentList.Add`로 보존합니다. 스크립트에 사용자별 드라이브 경로를 하드코딩하지 마세요. `BWClient`에는 공개 중지 API가 없으므로 시간 초과 시 스크립트가 시작한 Probe PID만 종료합니다.

## 4. Probe 로그와 종료 코드

실행별 로그: `logs/connection-probe-<runId>.jsonl`. 모든 행에 `runId`를 기록합니다.

```text
timestamp, level, event, runId, elapsedMs, frame, playerId, race,
minerals, gas, supplyUsed, supplyTotal, selfUnitCount, errorCode, message
```

- 경기 시작 시 프레임, 플레이어 ID, 종족, 자원, 보급량, 아군 유닛 수를 읽습니다.
- 읽을 수 없는 값은 `null`이며, 필드명과 원인을 빈도 제한된 WARN 로그로 남깁니다.
- 보급량은 BWAPI 내부 단위입니다. 화면 표시량은 대략 내부 값의 절반입니다.
- 이벤트: `PROCESS_STARTED`, `WAITING_FOR_BRIDGE`, `MATCH_STARTED`, `MATCH_ENDED`, `FAILED`. `CONNECTED`는 기록하지 않습니다.

분류 가능한 오류 코드: `WINDOWS_API_UNAVAILABLE`, `MATCH_START_WAIT_EXCEEDED`, `NO_BRIDGE_OR_WAITING`, `OVERALL_RUN_TIMEOUT`, `JBWAPI_PIN_MISMATCH`.

| 종료 코드 | 의미 |
|---|---|
| 0 | Probe 오류 없이 완료 |
| 1 | 프로세스 시작 실패, 지원하지 않는 호스트 또는 잘못된 Java |
| 2 | 사용법 오류 또는 JAR 누락 |
| 3 | 설정 범위 또는 파싱 오류 |
| 4 | 로그 디렉터리 생성 실패 |
| 5 | 잘못된 작업 디렉터리 |
| 6 | 경기 시작 대기 또는 전체 실행 시간 초과 |
| 7 | 실행 실패. 예: Linux에서 Windows API 사용 불가 |
| 8 | JBWAPI 서브모듈 SHA 불일치 |

## 5. 테스트와 검증 원칙

```bash
mvn test
mvn verify
```

- `mvn test`: 단위·프로세스 내부 오프라인 테스트
- `mvn verify`: 브리지 없는 프로세스 통합 테스트 포함

```powershell
pwsh -File src/test/powershell/Harden.Tests.ps1
pwsh -File src/test/powershell/ScriptSmoke.Tests.ps1
pwsh -File src/test/powershell/StartPurpleWaveRemaster.Tests.ps1
pwsh -File src/test/powershell/StartRemasterBot.Tests.ps1
pwsh -File src/test/powershell/ExportMatchReport.Tests.ps1
```

`Harden.Tests.ps1`은 supervisor·인수 전달·시간 초과 회귀를 MOCK 환경에서 확인합니다. `StartPurpleWaveRemaster.Tests.ps1` / `StartRemasterBot.Tests.ps1`은 원클릭 런처의 오프라인 MOCK(StarCraft 미설치·SkipAttach·JavaJar/NativeExe·Run-Remaster 동기화 등)입니다. `ExportMatchReport.Tests.ps1`은 샘플 `bridge.log` 파서·리포트 출력 검사입니다. `RunMatchSeries.Tests.ps1`은 시리즈 런너 구문 검사와 `-WhatIf`/mock-log 집계입니다. 게임 없는 Windows CI는 `.github/workflows/windows-probe.yml`에 있습니다.

빌드 성공, MOCK·오프라인 테스트 PASS, Probe 실데이터 수신, PurpleWave 실게임 동작, 경기 종료 검증은 서로 다른 단계입니다. 한 단계의 성공을 전체 호환성 PASS로 확대 해석하지 마세요.
