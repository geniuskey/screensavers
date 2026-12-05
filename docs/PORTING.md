# 작품 이식 가이드

원본: `~/git/geniuskey/gallery/src/artworks/<id>-<slug>/` (`artwork.ts`, `meta.ts`, 보조 `.ts`).
결과: `src/art/<id>-<slug>.c` 하나. 기준 예시는 `src/art/005-interference.c`.

## 대응 관계

| 갤러리 (TS) | 여기 (C) |
| --- | --- |
| `meta.params` 기본값 | `static const ParamDef PARAMS[]` — 키 이름 그대로 |
| `meta.references` | `static const RefDef REFS[]` — `{seed, "key=value key=value"}`, 원본 순서 그대로 |
| `this.num('k')` / `str` / `bool` | `P_num(&ctx->params,"k")` / `P_str` / `P_bool` / `P_is` |
| `createRng(seed)`, `.next/.range/.int/.gaussian/.fork` | `rng_init`, `rng_next/range/int/gaussian`, `rng_fork_str/num` — 비트 단위로 같다 |
| `getPalette`, `hexToRgb`, `rampTexture`, `sampleRamp` | `ss_palette`, `ss_hex`, `ss_ramp_lut`/`ss_ramp_texture`, `ss_sample_ramp` |
| `setup` + `reset` | `init` |
| `update(frame)` | `update` — 고정 스텝 하나 |
| `render(frame)` | `render` — `ss_screen_fbo`에 그린다 |
| `onResize` | `resize` (NULL이면 러너가 작품을 새로 시작) |
| `viewport.pixelWidth/Height`, `dpr` | `ctx->w`, `ctx->h`, `ctx->dpr` (CSS 폭 = `w/dpr`) |
| `this.quality` | `ctx->quality` (`Q_LOW/Q_MEDIUM/Q_HIGH`) |
| `FULLSCREEN_VERTEX` | `SS_FULLSCREEN_VERTEX` |

## 규칙

- 최종 그림은 framebuffer `ss_screen_fbo`에. 0에 그리지 않는다.
- core profile이다: VAO 0으로 그리지 않는다. 속성 없는 전체 화면 삼각형은 `ss_fullscreen()` (`ss_empty_vao` 사용).
- GLSL은 원본 그대로 붙인다. `#version 300 es`는 `ss_program()`이 `#version 330 core`로 바꾼다.
- 무작위는 전부 `ctx->seed`에서. `rand()`/시간 금지.
- `init`이 받은 `ctx` 포인터는 인스턴스가 살아 있는 동안 유효하고 resize 때 갱신된다.
- `destroy`에서 만든 GL 객체를 모두 지운다 (변주 전환마다 init/destroy가 반복된다).
- 인터랙션(포인터, 카메라 드래그), 상태 표시(`getStatus`), 오디오는 옮기지 않는다.
- 필요한 GL 함수가 `ssgl.h`의 `SSGL_FUNCS`에 없으면 추가한다.

## 검증

```sh
make snap ART=<id>-<slug>
./build/mac/<id>-<slug> build/shots/<id> 960 540 <ref> 2 10 30   # 2/10/30초 시점 PPM
sips -s format png build/shots/<id>-10s.ppm --out build/shots/<id>-10s.png
make ART=<id>-<slug>                                              # Windows .scr 경고 없이
```
갤러리 썸네일(`thumbnail.webp`)이나 사이트의 같은 reference와 눈으로 비교한다.
