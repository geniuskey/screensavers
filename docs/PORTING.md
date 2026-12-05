# 작품 이식 가이드

원본: `~/git/geniuskey/gallery/src/artworks/<id>-<slug>/` (`artwork.ts`, `meta.ts`, 보조 `.ts`).
결과: `src/art/<id>-<slug>.c` 하나와, 거기서 include하는 생성 헤더 `src/art/gen/<id>-<slug>.h`. 기준 예시는 `src/art/005-interference.c`.

## 갤러리가 원본이다

셰이더, 파라미터, references는 옮겨 적지 않고 `tools/gallery-sync.mjs`로 생성한다.

```sh
node tools/gallery-sync.mjs          # src/art/gen/*.h 생성 (../gallery 필요)
node tools/gallery-sync.mjs --check  # 생성 헤더가 낡았거나 PORTED_FROM이 갤러리 버전과 다르면 exit 1
```

생성 헤더에 들어 있는 것:
- 작품 모듈(`artwork.ts`와 보조 `.ts`)의 최상위 GLSL 문자열 전부. TS 이름 그대로이고 `${...}`는 풀린 상태다. 예: `FRAGMENT`, `PRESENT_FRAGMENT`
- `PARAMS[]`(meta.params), `REFS[]`(meta.references, 원본 순서)
- `GALLERY_VERSION`(meta.version)

포트는 이렇게 시작한다.

```c
#include "../core/ss.h"
#include "gen/005-interference.h" /* shaders, PARAMS, REFS: tools/gallery-sync.mjs */

#define PORTED_FROM "2.0.0" /* the gallery version this port follows */
```

`PORTED_FROM`은 C 코드(uniform 설정, 시뮬레이션, 패스 순서)가 따르는 갤러리 버전이다.
갤러리에서 작품이 바뀌면 sync를 다시 돌린다. GLSL은 자동으로 따라오고, `--check`가 버전 차이를 알린다.
C 쪽을 새 버전에 맞게 고친 뒤 `PORTED_FROM`을 올린다. 포트가 쓰는 셰이더 이름이 갤러리에서 사라지면 컴파일 에러가 난다.

갤러리에 없는 셰이더만 포트에 직접 쓴다. three.js 내장 패스나 머티리얼(OutputPass 등가, MeshPhysicalMaterial 대체)이 그런 경우다.

## 대응 관계

| 갤러리 (TS) | 여기 (C) |
| --- | --- |
| `meta.params` 기본값 | `PARAMS[]` — 생성 헤더에 있다 |
| `meta.references` | `REFS[]` — 생성 헤더에 있다 (`{seed, "key=value key=value"}`, 원본 순서) |
| 최상위 GLSL 상수 (`const FRAGMENT = /* glsl */ \`...\``) | 같은 이름의 `static const char FRAGMENT[]` — 생성 헤더에 있다 |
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
- GLSL은 붙이지 않고 생성 헤더의 것을 쓴다. `#version 300 es`는 `ss_program()`이 `#version 330 core`로 바꾼다.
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

## three.js 작품: `ss3d.h`

`renderer: 'three'`인 작품(001, 018, 023, 042)은 `#include "../core/ss3d.h"`(헤더 전용, `static inline`)로 옮긴다.
API 모양보다 결과 그림이 같게 하는 것이 목적이다.

| three.js | ss3d |
| --- | --- |
| `ShaderMaterial` (GLSL3 / GLSL1) | `s3_program(vs, fs, glsl3)` — three의 머리말(`projectionMatrix`, `modelViewMatrix`, `viewMatrix`, `modelMatrix`, `normalMatrix`, `cameraPosition`, `position`/`normal`/`uv` = 위치 0/1/2)을 붙이므로 GLSL을 그대로 붙인다 |
| `ShaderPass` (gl_FragColor, `vUv`) | `s3_pass_program(fs)` + `s3_pass(prog, loc, src, dst_fbo, w, h)` |
| 매 draw의 행렬 uniform | `s3_set_matrices(prog, &cam, model)` |
| `PerspectiveCamera` + `lookAt` (+ `rotateZ`) | `S3Camera`, `s3_camera_init/look/roll`, `s3_orbit_zup/yup` (az/el/dist), `s3_orbit_step` |
| `Matrix4` | `S3Mat` (열 우선), `s3_mul/translate/scale/rot_x/y/z/axis/inverse/perspective` |
| `WebGLRenderTarget({type: HalfFloatType, depthBuffer, samples})` | `S3Target`, `s3_target_init(t, w, h, depth, samples)`, `s3_target_begin(t, clear)` / `s3_target_end(t)` (MSAA 해소) |
| `UnrealBloomPass(res, strength, radius, threshold)` | `S3Bloom`, `s3_bloom_apply(b, src_tex, src_fbo, w, h, strength, radius, threshold)` — r187과 패스 단위로 같다 |
| `OutputPass` (tone mapping + sRGB) | `S3Output`, `s3_output(o, src, dst, w, h, S3_TONE_ACES, exposure)` (AgX/Neutral/Reinhard/Linear도 있음) |
| `DataTexture` + `SRGBColorSpace` 팔레트 | `s3_srgb_lut(stops, n)` (SRGB8_ALPHA8: 표본 추출 때 선형으로 풀린다) |
| `new Color('#hex')` | `s3_hex_linear` (선형), `s3_ramp_linear` (`srgbToLinear(sampleRamp(...))`) |
| `SphereGeometry` | `s3_sphere(&mesh, r, ws, hs)`, `S3Mesh` |

색 관리: 장면이 보는 색은 모두 선형 sRGB, 장면은 half-float 타깃에 그리고, sRGB 인코딩은 `OutputPass`(또는 작품 자신의 마지막 패스)에서만 한다.
파이프라인은 원본 composer의 패스 순서를 그대로 따른다(예: Render → Compress → Bloom → Output → Finish).
블렌딩: `CustomBlending One/One` → `glBlendFunc(GL_ONE, GL_ONE)`, `AdditiveBlending`(비 premultiplied) → `glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ONE)`.
`FrontSide`는 뒷면 컬링(CCW 앞면), `DoubleSide`는 컬링 없음. `gl_PointSize`를 쓰면 `glEnable(GL_PROGRAM_POINT_SIZE)`.
reference에 `view`가 있으면 갤러리는 그 시점을 reference의 `frame`에 적용한다. 화면보호기는 0프레임에서 시작하므로 궤도를 그만큼 되감아 그 프레임에 같은 시점이 되게 한다(001, 018 참고).

## Canvas 2D 작품: `c2d.h`

`renderer: 'canvas2d'`인 작품(004, 006, 010, 011, 014, 022, 026, 027, 031, 034, 035, 039, 048)은
`#include "../core/c2d.h"`로 옮긴다. `C2D *` 하나가 캔버스 하나와 그 2D 컨텍스트(변환·스타일·clip·save 스택)이므로
`ctx.foo(...)`를 `c2d_foo(g, ...)`로 거의 줄 단위로 옮긴다. 완성 예: `src/art/004-golden-growth.c`, `src/art/010-unpredictable-motion.c`.

| Canvas 2D | c2d |
| --- | --- |
| 작품 캔버스 (`Canvas2DArtwork`, `alpha:false`, `setTransform(dpr,…)`) | `g = c2d_new_main(ctx)`; `resize`에서 `c2d_resize_main(g, ctx)`; `render` 끝에 `c2d_present(g)` |
| `document.createElement('canvas')` + `getContext('2d')`, `canvas.width/height =` | `c2d_new(w, h)` (투명), `c2d_resize(c, w, h)` (지우고 상태 초기화), `c2d_width/height`, `c2d_free` |
| `save/restore`, `setTransform/transform/translate/rotate/scale/resetTransform` | 같은 이름: `c2d_save`, `c2d_set_transform`, … |
| `globalAlpha`, `globalCompositeOperation` | `c2d_global_alpha`, `c2d_composite(g, C2D_LIGHTER)` 또는 `c2d_composite_str(g, "lighter")` |
| `fillStyle/strokeStyle = 'css'` | `c2d_fill_css/c2d_stroke_css` (매 프레임 쓰는 색은 `C2DColor c = c2d_css(...)`로 미리 파싱해 `c2d_fill_color/c2d_stroke_color`) |
| `createLinearGradient/createRadialGradient` + `addColorStop` | `C2DPaint p = c2d_linear_gradient(...)` / `c2d_radial_gradient(...)`, `c2d_add_stop(&p, t, col)` / `c2d_add_stop_css`, `c2d_fill_paint(g, &p)` (값 복사) |
| `createPattern(canvas, 'repeat')` | `C2DPaint p = c2d_pattern(canvas)` |
| `lineWidth/lineCap/lineJoin/miterLimit/setLineDash/lineDashOffset` | `c2d_line_width`, `c2d_line_cap(C2D_BUTT/ROUND/SQUARE)`, `c2d_line_join(C2D_MITER/C2D_ROUND_JOIN/C2D_BEVEL)`, `c2d_miter_limit`, `c2d_line_dash(g, segs, n)`, `c2d_line_dash_offset` |
| `beginPath/moveTo/lineTo/quadraticCurveTo/bezierCurveTo/arc/arcTo/ellipse/rect/closePath` | 같은 이름 (`c2d_quadratic_curve_to`, `c2d_bezier_curve_to`, `c2d_arc(g, x, y, r, a0, a1, ccw)`…) |
| `fill()`, `fill('evenodd')`, `stroke()`, `clip()` | `c2d_fill`, `c2d_fill_rule(g, C2D_EVENODD)`, `c2d_stroke`, `c2d_clip` / `c2d_clip_rule` |
| `fillRect/strokeRect/clearRect` | `c2d_fill_rect/c2d_stroke_rect/c2d_clear_rect` |
| `new Path2D()` + 메서드, `fill(path)`, `stroke(path)`, `clip(path)` | `c2d_path_new()`, `c2d_path_move_to(p, …)` 등, `c2d_fill_path(g, p, rule)`, `c2d_stroke_path`, `c2d_clip_path`, `c2d_path_reset`, `c2d_path_free` |
| `drawImage(c, dx, dy)` / `(c, dx, dy, dw, dh)` / `(c, sx, sy, sw, sh, dx, dy, dw, dh)` | `c2d_draw_image` / `c2d_draw_image_scaled` / `c2d_draw_image_sub` |
| `imageSmoothingEnabled/Quality` | `c2d_image_smoothing(g, on)`, `c2d_image_smoothing_quality(g, C2D_SMOOTH_HIGH)` (확대 시 bicubic, 축소 시 mipmap) |
| `createImageData` + `putImageData(img, dx, dy)` | 비 premultiplied RGBA8 버퍼(`uint8_t[w*h*4]`, 윗줄부터; `Uint32Array` 뷰는 `uint32_t` 리틀엔디언 `A<<24|B<<16|G<<8|R`) + `c2d_put_image_data(c, buf, w, h, dx, dy)` |
| `shadowColor/Blur/OffsetX/Y` | `c2d_shadow(g, col, blur, ox, oy)` / `c2d_shadow_none(g)` (fill·stroke에만) |

동작:
- 모든 캔버스는 지속되는 RGBA8(premultiplied) 이미지다. 브라우저처럼 8비트로 합성되므로 잔상(trail)·페이드가 같은 방식으로 쌓인다.
- 안티에일리어싱은 MSAA(가능하면 8×, 2.2 Mpx 넘으면 4×; macOS 스냅샷은 4×). 1 장치 픽셀보다 가는 선은 1픽셀 폭에 알파를 비례해 줄여 그린다.
- fill/stroke 한 번은 각 픽셀을 한 번만 덮는다(경로가 자기와 겹쳐도 알파가 진해지지 않는다). 서로 다른 stroke끼리는 브라우저처럼 겹쳐 쌓인다.
- 수천 개의 작은 stroke도 한두 번의 draw call로 묶인다. 묶음을 깨는 것은 합성 모드·그라디언트·패턴/이미지 텍스처·clip 변경과 그리는 캔버스의 전환이다(전환할 때마다 캔버스 전체를 한 번씩 복사하므로, 오프스크린 캔버스를 오가는 일은 프레임당 몇 번으로).
- 합성: `source-over`, `lighter`, `screen`, `destination-out`은 GL 블렌딩으로 정확하다. `multiply`는 불투명 캔버스(메인)에서 GL 블렌딩, 투명 캔버스에서는 도형마다 대상을 읽어 정확히 계산한다(느림). `overlay`는 항상 도형마다 대상을 읽는다: 큰 도형 몇 개에만 쓴다.
- 그라디언트는 표준대로 비 premultiplied로 보간하고 ±0.5/255 디더링을 넣는다. 패턴은 `repeat`만 있다. 텍스트·`getImageData`는 없다.
- `c2d_blur(c, sigma)`는 캔버스 전체를 제자리에서 가우시안 흐림한다(그림자도 이것으로 만든다).
- c2d는 GL 상태(프레임버퍼, 블렌드, depth/stencil, 프로그램, VAO, 뷰포트)를 바꾼다. 같은 작품에서 직접 GL을 쓰려면 먼저 `c2d_flush()`를 부르고 필요한 상태를 모두 다시 설정한다.
- 갤러리의 sprite 캔버스 수백 개는 그대로 `c2d_new`로 만들어도 되지만, 004처럼 한 장의 아틀라스에 모아 `c2d_draw_image_sub`로 그리면 draw call이 크게 준다(그림은 같다).
- 결정적 시뮬레이션(카오스)이 있으면 FMA 축약을 막는다: `#ifdef __clang__` / `#pragma STDC FP_CONTRACT OFF` (010 참고).
