# FH2 direct-play race transition test prompt

아래 절차를 실제 Windows 테스트 세션에서 실행한다. 이번 개발/CI 세션에서는
게임을 실행하지 않았다. 이 파일의 문구나 CI PASS를 실게임 PASS로 바꾸지 않는다.

## 1. 소스·아티팩트와 기존 설치 확인

저장소는 `Superl3/Azimuth-DLSS`, 테스트 개발 브랜치는
`experiment/fh2-direct-race-transition`이다. 이 브랜치는 설치된 프록시의 소스
`26682074a21ef7aceb056eb383a4e8bc88129078`을 부모로 하며 설치된 사이드카 소스
`6ce903c6a9c498916ec553992668a249d9853d52`를 포함한다. 기존 PR #10과 원본 개발
브랜치는 보존한다.

개발 응답에 지정된 **정확한 Actions run/commit**의
`azimuth-sr-experimental-windows-x64` 아티팩트를 별도 폴더로 내려받는다.
`azimuth-debug-windows-x64`는 전체 패키지가 아니다. 실행할 DLL과 로그 분석 도구는
같은 아티팩트에서 가져온다. 새 패키지의 `BUILD-MANIFEST.json`, `SHA256SUMS`,
`commit.txt`, Actions head SHA를 대조하고 아래 검사를 먼저 실행한다.

```powershell
# 패키지 디렉터리에서 실행. $expectedCommit은 지정된 CI의 전체40자리 SHA다.
python .\tools\write_build_manifest.py . --verify --expected-commit $expectedCommit
```

게임이 종료되어 있는지 확인한다. `F:\Games\Azimuth`의 현재 검증 설치는 HDR
Quality, HUD Delta, NoJitter, ProducerGpuWait, NR Render(Pre-SR), 기존 ReShade front,
기존 MFG Unlock `ForceMultiplier=3`이다. 기존 `azimuth_owned_play.ini`는
Enabled=1/HDR=1/Multiplier=3, `data\azimuth.ini`의 resolution=1080에서 실제
2592×1080→3840×1600이었다. 설치 전 원본 백업과 현재 검증 빌드 백업을 구분한다.

기존 `Set-FH2DirectPlay.ps1 -Action Status`와 `installed-files.json`을 먼저 확인한다.
그 스크립트는 원래 로컬 작업 폴더의 파일이며 이 아티팩트에 포함됐다고 가정하지
않는다. 필요하면 실제 스크립트를 읽어 지원 인자를 확인한다.

업데이트 전 DLL 3개와 INI를 새 테스트 백업으로 복사하고 SHA-256을 기록한다.
이 ReShade-front 설치에서 패키지 `dxgi.dll`의 대상은 **`dxgi-dlaa.dll`**이다.
패키지의 `azimuth_ngx.dll`, `azimuth_streamline_live.dll`은 같은 이름의 설치 파일에
대응한다. 게임 앞단 `dxgi.dll`, ReShade.ini, NR/MFG addon, NVIDIA runtime DLL,
원본 복원 백업을 보존한다. 실패하면 이번 업데이트 직전의 검증 빌드로 복귀한다.

패키지 `azimuth_owned_play.ini`는 Enabled=0인 **템플릿**이다. 이를 기존 INI에
통째로 덮어쓰지 않는다. 기존 설정·인코딩을 보존하며 `[Play] TransitionTrace=1`
항목만 추가/변경한다. 게임 INI의 UTF-16 등 기존 인코딩도 보존한다. Smooth Motion
OFF와 기존 런타임/Unlock 설정을 확인하고, 설치 3 DLL의 실제 해시가 새 manifest와
일치하는지 기록한다. 불일치하면 실행하지 않는다.

## 2. 캡처와 phase 경계

`azimuth.exe`를 평소처럼 직접 실행해 Play→자유 주행으로 진입한다. 외부 ReadyFile은
사용하지 않는다. 자동 조작이 가능하면 기존에 검증된 조작 경로로 진행한다.
초기 타이틀/지도에서 FG 태그가 없는지와 자유 주행 이후 최초 태그를 구분한다.
이번 레이스 구간에는 ReShade 메뉴를 열거나 NR을 토글하지 않는다.

세션별로 원본 `azimuth_dlaa.log`, `azimuth-play-logs\fg-live.log`,
`FH2_ExtraOptions.log`, ReShade.log, 설정/해시, PresentMon CSV와 시간 있는 화면
캡처를 보존한다. 실제 로그 위치는 실행 후 확인한다. 기존 로그를 이번 실행의
로그에 덧붙이거나 이전 세션과 섞지 않는다. PresentMon은 설치 버전의 도움말을
확인하고 이번 시험의 PID·프로세스만 추적한다. 다른 모니터링 프로세스를 종료하지
않는다.

`TRANSITION_CLOCK`의 session/PID/processStartFileTime/QPC frequency가 두 로그에서
일치하는지 확인한다. 부재·충돌 시 시간을 추정하지 말고 계측 실패를 기록한다.
기존 Extra Options의 lifecycle은 `observation=log_poll`이므로 실제 엔진 전환 시각이
아니다. 컷신 경계는 화면 관측/영상으로 별도로 기록한다.

각 경계를 관측한 시점에 아래 marker helper를 호출한다. 이것은 게임을 조작하지
않고 외부 관측 시각만 남긴다. `$gameProcess`는 이번 Azimuth의 유일한 검증 PID이며,
`$capture`는 이미 만든 이번 캡처 폴더다. 여러 Azimuth가 있으면 임의 선택하지 않는다.

```powershell
.\Write-FH2TransitionMarker.ps1 `
  -Output (Join-Path $capture 'race-phases.jsonl') `
  -GameProcessId $gameProcess.Id -ExpectedProcessName azimuth -Phase freeroam
```

같은 명령의 Phase를 `loading`, `cutscene`, `driving`, `end`로 바꾸어 기록한다.
`end`는 게임 종료 전에 기록한다. 세션 식별자는 PID와 프로세스 시작 시각으로 자동
생성된다. 관측 지연을 실제로 알 때만 `-ObservationUncertaintyMs`를 명시한다.
모르면 기본 null을 유지한다. 컷신 경계를 관측하지 못했다면 NOT_EXERCISED다.

## 3. 한 번의 짧은 레이스 시작 전환

1. 자유 주행을 약20–30초 관측해 SR Final, 정상 SDK 상태, 요청 generated=2,
   현재 multiplier=3, 정상 Present와 표시 간격의 기준을 확보한다.
2. 가까운 이벤트 한 번에 진입한다. 자유 주행→이벤트 로딩→레이스 전 3D 컷신→
   조작 가능한 주행 시작을 각각 phase marker와 화면 캡처로 기록한다.
3. 주행 시작 뒤 약10–20초 관측한다. 레이스 구간 전체에서 NR/ReShade 설정을
   고정한다. 유효 입력 없는 로딩에 FG를 켜거나 이전 패킷을 재사용하지 않는다.
4. 같은 세션에서 가능한 정상 경로로 자유 주행 복귀를 짧게 확인한다. 별도 구간을
   표시한 뒤 ReShade overlay를 약3초 열고 닫아 `reshade_open`/`reshade_closed`
   marker를 남기고 약5–10초 복귀를 관측한다. NR은 토글하지 않는다.
5. `end` marker를 기록하고 게임을 정상 종료한다. 이번에 시작한 전용 PresentMon과
   캡처만 종료한다. 오류·정지·장치 제거가 나면 추가 반복이나 ResizeBuffers1 우회
   실험을 하지 말고 해당 실패 자료부터 보존한다.

이번 범위에서는 배율 변경, 런타임/Unlock 교체, 새 GPU 대기 삽입, ResizeBuffers1
우회, 강제 FG, 입력 검증 완화를 하지 않는다. 실제 화면의 HUD 분리·고스트·색/HDR
이상·끊김도 기록하며 평균 FPS만으로 통과시키지 않는다.

## 4. 구간별 원인과 복귀 시간 분석

같은 session/PID와 generation/Resolve/packet/call/token을 연결한다. 필요하면
recording/queue/fence/destination도 대조한다.

- SR: `POSTFX_CANDIDATE`의 expected/input/target, claimed/invalidated와 정확한
  rejection reason, `POSTFX_GATE`, `FINAL_CANDIDATE`, `FINAL_SUBMITTED`를 연결한다.
  무관한 후보를 건너뛴 사실만으로 그 프레임 전체를 실패라고 판정하지 않는다.
- 입력: Camera/Core/Final 존재, submitted/retired 및 GPU 완료, cameraValid,
  current generation, cutoff 이후 packet, SDK 참조·소비 fence를 확인한다.
- 출력: 현재 transfer 증거, `OWNED_OUTPUT_SUBMIT`, 해당 queue/fence를 확인한다.
  과거의 outputPreflight=1을 현재 출력 복사 완료라고 해석하지 않는다.
- FG: 첫 실제 차단 사유와 OFF, menu qualification, 새 reset=1 tag를 구분한다.
  입력이 먼저 끊겼는지, 완성 입력은 있는데 출력 경로나 gate가 먼저 막혔는지
  판정한다. 원인을 시간순으로 확정할 증거가 없으면 UNKNOWN이다.
- 시간: 구간 경계→첫 차단, **첫 관측된 유효 입력→새 FG 태그**, tag→원래 Present
  반환(`PRESENT_FORWARD.qpcEnd`), SDK query 시작/끝 및 최종 관측을 각각 기록한다.
  GPU 준비를 처음 관측한 시각과 실제 GPU 준비 완료 시각을 구분한다.
- 표시: 같은 PID·물리 swapchain·시간창의 PresentMon/영상으로 별도 확인한다.
  SDK 출력 수는 표시 proof가 아니며, FrameType이 Application이면 원본/생성을
  미분류로 유지한다. 실제 새 픽셀 표시 시각을 연결하지 못하면 NOT_MEASURED다.

```powershell
# 실제 물리 swapchain 주소는 이번 CSV/로그로 검증한 값을 쓴다.
python .\tools\analyze_fh2_transition.py `
  (Join-Path $capture 'fg-live.log') `
  (Join-Path $capture 'azimuth_dlaa.log') `
  --markers (Join-Path $capture 'race-phases.jsonl') `
  --presentmon (Join-Path $capture 'presentmon.csv') `
  --pid $gameProcess.Id --swapchain $physicalSwapchain `
  --completeness full |
  Set-Content -Encoding utf8 (Join-Path $capture 'transition-analysis.json')
```

`--completeness full`은 원본 전체 로그를 보존했다는 작업자의 선언이며 도구가 완전성을
자동 검증했다는 뜻이 아니다. 일부 발췌만 분석하면 `excerpt`를 사용한다. 새 로그에
clock이 있으면 10MHz 등 임의 frequency를 강제로 지정하지 않는다.

## 5. 판정과 결과물

구간마다 PASS/FAIL/NOT_EXERCISED/NOT_MEASURED/UNKNOWN을 분리한다. 특히 **컷신에
들어가 보지 않았거나 경계를 확정하지 못한 시험을 PASS로 올리지 않는다.** 컷신에서
유효한 동일 프레임 입력이 계속되는데 FG가 OFF되면 first blocker와 전체 근거를
남긴다. 로딩 중 유효 입력이 없어 OFF인 것은 그 자체로 실패가 아니다. stale packet,
cutoff 이전 태그, 잘못된 generation, 미완료 GPU/SDK fence 재사용은 실패다.

결과 ZIP 이름은 `FH2-<새커밋앞7자리>-RACE-TRANSITION-evidence.zip`으로 한다.
`TEST-REPORT.md`, 새 BUILD-MANIFEST와 실제 설치/설정 해시, source inventory,
phase JSONL, 원본 또는 분명히 표시된 로그 발췌, 분석 JSON, 같은 시간창의 PresentMon,
타임스탬프 있는 화면 캡처, `MANIFEST.sha256`을 포함한다. 큰 원본은 로컬에 그대로
보관하고 파일 경로·크기·해시를 남긴다. 짧은 발췌만으로 전체 tag/표시 총계를 새로
검증했다고 쓰지 않는다. NVIDIA runtime나 게임 콘텐츠를 증거 ZIP에 넣지 않는다.

마지막에 TransitionTrace를0으로 되돌린다. 새 빌드가 실패하면 게임 종료 후 이번
업데이트 직전의 검증 설치로 복원하고 해시를 확인한다. 통과 시 새 빌드 유지 여부와
설정, 게임/캡처 종료 여부를 명시한다. 추가 장시간·배율·resize 시험은 별도 과제로
남긴다.
