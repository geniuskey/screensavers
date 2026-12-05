# GALLERY Screensavers

[GALLERY](https://gallery.euiyun.com)의 작품을 Windows 화면 보호기로 옮긴 것이다. 작품 하나가 `.scr` 파일 하나다.

- **로컬 전용**: 웹뷰도, 네트워크도, 런타임 설치도 없다. C + Win32 + OpenGL 3.3, 정적 링크된 실행 파일 하나 (~65 KB).
- **원본과 같은 그림**: 갤러리 엔진의 시드 RNG(sfc32), 팔레트(OKLab 램프), 고정 스텝 러너, 품질 예산을 그대로 옮겼다. GLSL은 원본을 그대로 쓴다.
- **큐레이션된 변주**: 각 작품의 references(시드 + 파라미터)를 차례로 보여 주고, 설정한 간격마다 검은색을 거쳐 다음 변주로 넘어간다.
- **멀티 모니터**: 모니터마다 각자 다른 변주로 시작한다. 품질은 자동(느리면 한 단계씩 낮춤) 또는 수동.

## 설치

`build/win/<번호>-<slug>.scr`을 우클릭 → **설치**. 또는 `C:\Windows\System32`에 복사하면 화면 보호기 목록에 `GALLERY 005 · Interference`처럼 나온다.
설정(품질, 변주 간격)은 모든 GALLERY 화면 보호기가 공유한다 (`HKCU\Software\EUIYUN\Gallery Screensaver`).

## 빌드 (macOS / Linux)

```sh
brew install mingw-w64        # 한 번
make                          # build/win/*.scr 전부
make ART=005-interference     # 하나만
make snap ART=005-interference && ./build/mac/005-interference out 960 540 0 10   # 검증용 스냅샷 (macOS)
```

## 구조

| 경로 | 내용 |
| --- | --- |
| `src/core/ss.h` | 작품 계약(`ArtDesc`), RNG, 팔레트, 파라미터, GL 헬퍼, 러너 |
| `src/core/present.c` | 예산 해상도의 오프스크린 타깃 → 창으로 스케일 + 페이드 |
| `src/core/ssgl.*` | GL 3.3 함수 로더 (Windows) |
| `src/host/win32.c` | 화면 보호기 프로토콜 `/s` `/p` `/c`, 모니터별 창, 설정 대화상자 |
| `src/host/snap_mac.c` | macOS 오프스크린 렌더러 — 이식 검증용, 배포 안 함 |
| `src/art/<id>-<slug>.c` | 작품 하나 |

이식 규칙은 [docs/PORTING.md](docs/PORTING.md).

© EUIYUN. All rights reserved.
