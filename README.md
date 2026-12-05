# GALLERY Screensavers

[GALLERY](https://gallery.euiyun.com)의 작품을 Windows 화면 보호기로 옮긴 것이다. 작품 하나가 `.scr` 파일 하나다. 60점 전부.

**받기: [pages.euiyun.com/screensavers](https://pages.euiyun.com/screensavers/)**

- **로컬 전용**: 웹뷰도, 네트워크도, 런타임 설치도 없다. C + Win32 + OpenGL 3.3, 정적 링크된 실행 파일 하나 (작품당 120–180 KB).
- **원본과 같은 그림**: 갤러리 엔진의 시드 RNG(sfc32), 팔레트(OKLab 램프), 고정 스텝 러너, 품질 예산을 그대로 옮겼다. GLSL은 원본을 그대로 쓴다.
- **큐레이션된 변주**: 각 작품의 references(시드 + 파라미터)를 차례로 보여 주고, 설정한 간격마다 검은색을 거쳐 다음 변주로 넘어간다.
- **멀티 모니터**: 모니터마다 각자 다른 변주로 시작한다. 품질은 자동(느리면 한 단계씩 낮춤) 또는 수동.

## 작품

| # | Title | 제목 |
| --- | --- | --- |
| 001 | Strange Attractor | 기이한 끌개 |
| 002 | Invisible Currents | 보이지 않는 흐름 |
| 003 | The Living Pattern | 살아 있는 무늬 |
| 004 | Golden Growth | 황금의 성장 |
| 005 | Interference | 간섭 |
| 006 | Drawing with Frequencies | 진동수로 그리기 |
| 007 | Territories | 영역 |
| 008 | Infinite Boundary | 무한한 경계 |
| 009 | Life from Nothing | 무에서 생명으로 |
| 010 | Unpredictable Motion | 예측할 수 없는 운동 |
| 011 | Filling the Void | 공백을 채우다 |
| 012 | Collective Intelligence | 집단 지성 |
| 013 | Lines of Force | 역선 |
| 014 | Celestial Mechanics | 천체의 운행 |
| 015 | Sound Made Visible | 보이는 소리 |
| 016 | Spontaneous Order | 저절로 생긴 질서 |
| 017 | Three Magnets | 세 개의 자석 |
| 018 | Captive Light | 붙잡힌 빛 |
| 019 | Rising Heat | 오르는 열 |
| 020 | Bent Light | 휘어진 빛 |
| 021 | Attraction and Repulsion | 끌림과 밀침 |
| 022 | Restless Matter | 멈추지 않는 것 |
| 023 | Least Area | 가장 작은 넓이 |
| 024 | Tides | 조석 |
| 025 | The Shortest Way | 가장 짧은 길 |
| 026 | Erased Wanderings | 지워진 헤맴 |
| 027 | The Round Trip | 한 바퀴 |
| 028 | Worn Paths | 닳은 길 |
| 029 | Left or Right | 왼쪽 아니면 오른쪽 |
| 030 | The Way Down | 내려가는 길 |
| 031 | In Order | 차례 |
| 032 | Reaching | 뻗는 가지 |
| 033 | A Way Through | 건너가는 길 |
| 034 | The Tour of the Knight | 기사의 여행 |
| 035 | Trial and Error | 시행착오 |
| 036 | Hailstones | 우박수 |
| 037 | Accretion | 붙어 자라는 것 |
| 038 | Six-Fold | 여섯 갈래 |
| 039 | The Grammar of Plants | 풀의 문법 |
| 040 | Veins | 잎맥 |
| 041 | Folding | 주름 |
| 042 | The Shell | 조개 |
| 043 | Colony | 군체 |
| 044 | Without a Mind | 마음 없이 |
| 045 | Three Rivals | 세 맞수 |
| 046 | Drift | 부동 |
| 047 | Common Descent | 공통 조상 |
| 048 | Canopy | 숲지붕 |
| 049 | Nets of Light | 빛의 그물 |
| 050 | The Bow | 무지개 |
| 051 | Through Stone | 돌 속의 빛 |
| 052 | The Edge of Shadow | 그림자의 가장자리 |
| 053 | One at a Time | 한 번에 하나 |
| 054 | Under Strain | 눌린 유리 |
| 055 | Incandescence | 백열 |
| 056 | The Colour of Air | 공기의 빛깔 |
| 057 | Where the Electron Is | 전자가 있는 곳 |
| 058 | Cut Stone | 깎은 돌 |
| 059 | The Wave Enters Glass | 유리에 든 파동 |
| 060 | Every Path | 모든 길 |

## 설치

[Releases](https://github.com/geniuskey/screensavers/releases)에서 받은 `.scr`(또는 직접 빌드한 `build/win/<번호>-<slug>.scr`)을 우클릭 → **설치**. 또는 `C:\Windows\System32`에 복사하면 화면 보호기 목록에 `GALLERY 005 · Interference`처럼 나온다.
설정(품질, 변주 간격)은 모든 GALLERY 화면 보호기가 공유한다 (`HKCU\Software\EUIYUN\Gallery Screensaver`).

## 라이선스

All Rights Reserved — 작품 © 2026 EUIYUN. · by [Euiyun Lab](https://euiyun.com). 화면 보호기 파일은 누구나 무료로 받아 설치하고 쓸 수 있고, 수정하지 않은 사본은 무료로 나눠 줄 수 있다. 소스는 참고용으로 공개한다. 그 밖의 복제·수정·재배포·상업적 이용은 사전 허가가 필요하다. 자세한 내용은 [LICENSE](LICENSE).

## 빌드 (macOS / Linux)

```sh
brew install mingw-w64        # 한 번
make                          # build/win/*.scr 전부
make ART=005-interference     # 하나만
make snap ART=005-interference && ./build/mac/005-interference out 960 540 0 10   # 검증용 스냅샷 (macOS)
```

갤러리에서 작품이 바뀌었다면 먼저 생성 헤더를 갱신하고 어긋난 포트를 확인한다 (`../gallery` 필요):

```sh
node tools/gallery-sync.mjs --check   # 무엇이 어긋났는지
node tools/gallery-sync.mjs           # src/art/gen/*.h 갱신
```

새 릴리스나 갤러리 변경을 다운로드 페이지에 반영하려면 (macOS, `../gallery` 체크아웃과 `gh` 로그인 필요):

```sh
make snap && node tools/site.mjs    # build/site/에 데이터·렌더, site/에 이미지와 카탈로그
```

## 구조

| 경로 | 내용 |
| --- | --- |
| `src/core/ss.h` | 작품 계약(`ArtDesc`), RNG, 팔레트, 파라미터, GL 헬퍼, 러너 |
| `src/core/c2d.*` | Canvas 2D 부분집합의 GPU 구현 (Canvas 2D 작품용) |
| `src/core/ss3d.h` | three.js 대체: 행렬·카메라, UnrealBloomPass·OutputPass 등가 패스 (3D 작품용) |
| `src/core/present.c` | 예산 해상도의 오프스크린 타깃 → 창으로 스케일 + 페이드 |
| `src/core/ssgl.*` | GL 3.3 함수 로더 (Windows) |
| `src/host/win32.c` | 화면 보호기 프로토콜 `/s` `/p` `/c`, 모니터별 창, 설정 대화상자 |
| `src/host/snap_mac.c` | macOS 오프스크린 렌더러 — 이식 검증용, 배포 안 함 |
| `src/art/<id>-<slug>.c` | 작품 하나 |
| `src/art/gen/<id>-<slug>.h` | 갤러리에서 생성한 셰이더·PARAMS·REFS (`tools/gallery-sync.mjs`, 직접 고치지 않는다) |
| `site/` | 다운로드 페이지 (GitHub Pages, `.github/workflows/pages.yml`이 `main` 푸시마다 배포) |
| `tools/site.mjs` | 페이지의 작품 데이터·이미지 생성: 갤러리 메타데이터와 최신 릴리스를 읽고, 화면 보호기로 직접 렌더링한다 |

이식 규칙은 [docs/PORTING.md](docs/PORTING.md).

작품 © 2026 EUIYUN. · by [Euiyun Lab](https://euiyun.com)
