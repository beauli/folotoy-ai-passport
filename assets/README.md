<p align="right">
  <a href="README.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# Assets

This directory stores reusable fonts, images, music, sound effects, and battery profiles, organized by asset type.

Keep each asset in the matching subdirectory and document its destination, naming, integration method, and source/license. Do not mix binary assets with Markdown documentation.

## Fonts

Store reusable font files and generated font sources in `fonts/`.

- Use descriptive names that include the family, weight, size, and format when relevant.
- Document the source, license, character range, conversion command, and expected destination.
- Check Flash and internal-RAM impact before adding a font; the ESP32-C3 has no PSRAM.
- Do not commit fonts whose license does not permit redistribution.

### Shooter game UI subset (`app_font_16` / `app_font_20`)

The shooter game application renders Simplified Chinese UI text. The Montserrat
fonts enabled in `sdkconfig.defaults` contain no CJK glyphs, and the built-in
LVGL `source_han_sans_sc_16_cjk` font covers only 1456 code points and is
missing many of the characters this UI needs, so a purpose-built subset was
generated instead.

| Field | Value |
| --- | --- |
| Family and weight | Noto Sans SC, Regular (the Google Noto CJK build of Adobe Source Han Sans SC) |
| Font version | 2.004 — `name` table records `2.004;GOOG;NotoSansSC-Regular;ADOBE` |
| Source | [`notofonts/noto-cjk`](https://github.com/notofonts/noto-cjk), `Sans/SubsetOTF/SC/NotoSansSC-Regular.otf` |
| Source size and checksum | 8,331,336 bytes; SHA-256 `faa6c9df652116dde789d351359f3d7e5d2285a2b2a1f04a2d7244df706d5ea9` |
| License | SIL Open Font License 1.1 (<https://scripts.sil.org/OFL>), confirmed from the font's own `name` table license and license-URL records; the project may redistribute |
| Generated files | [`fonts/app_font_16.c`](fonts/app_font_16.c) — 142,084 bytes; [`fonts/app_font_20.c`](fonts/app_font_20.c) — 195,833 bytes |
| Exported symbols | `app_font_16`, `app_font_20` (both `const lv_font_t`) |
| Character inventory | [`fonts/shooter_font_symbols.txt`](fonts/shooter_font_symbols.txt) — the 113 unique non-ASCII characters passed to `--symbols`: the UI labels currently on screen, the U+00B7 middle dot, and the characters of superseded label wording. The list only ever grows, so regenerating a subset can never drop a glyph that some build still renders. |
| Coverage | Printable ASCII `0x20`-`0x7E` via `--range`, plus the inventory above: 208 code points and 208 glyphs per size |
| Tool | lv_font_conv 1.5.3, run with `npx --yes lv_font_conv@1.5.3` |
| Sizes and bit depth | 16 px and 20 px, `--bpp 4`, `--no-compress`, `--format lvgl`, `--lv-include lvgl.h` |
| Destination | Compiled into the `main` component; add both `.c` files to its sources and `LV_FONT_DECLARE()` each font in the page code. Menu labels use 16 px, titles use 20 px. |

Flash cost measured on the host: the `glyph_bitmap` payload is 17,335 bytes for
16 px and 26,346 bytes for 20 px; compiling each file produces about 21 KB and
30 KB of read-only data respectively. Both images are `const` and live in Flash,
not RAM, which matters because the ESP32-C3 target has no PSRAM.

Conversion commands (run from the repository root):

```bash
# The multi-megabyte source font is deliberately NOT committed. Fetch it to a
# scratch directory outside the repository first; if the GitHub raw endpoint is
# too slow, the jsDelivr gcore mirror below served the full file quickly.
FONT=/tmp/passport-font/NotoSansSC-Regular.otf
curl -sSL -o "$FONT" \
  "https://gcore.jsdelivr.net/gh/notofonts/noto-cjk@main/Sans/SubsetOTF/SC/NotoSansSC-Regular.otf"

SYMBOLS=$(cat assets/fonts/shooter_font_symbols.txt)

npx --yes lv_font_conv@1.5.3 \
  --font "$FONT" --size 16 --bpp 4 --format lvgl --no-compress \
  --lv-include lvgl.h --lv-font-name app_font_16 \
  --range 0x20-0x7e --symbols "$SYMBOLS" \
  -o assets/fonts/app_font_16.c

npx --yes lv_font_conv@1.5.3 \
  --font "$FONT" --size 20 --bpp 4 --format lvgl --no-compress \
  --lv-include lvgl.h --lv-font-name app_font_20 \
  --range 0x20-0x7e --symbols "$SYMBOLS" \
  -o assets/fonts/app_font_20.c
```

Both runs must exit 0 with empty stderr — lv_font_conv warns for every glyph it
cannot find, so any output there means silently dropped characters. Re-running
the commands reproduces the committed files byte for byte apart from the output
path echoed in each file's `Opts` header comment.

To verify coverage rather than trusting the exit code, parse each generated file
the way LVGL does at runtime: expand every `lv_font_fmt_txt_cmap_t cmaps[]`
entry (a contiguous `range_start .. range_start + range_length - 1` when
`.unicode_list = NULL`, otherwise `range_start` plus each offset in the named
`unicode_list_N[]`), then assert that all of `0x20`-`0x7E` and every inventory
character are present. This is what produced the 208-code-point figure above,
and the same check confirmed the built-in LVGL CJK font is missing 49 of the
inventory characters.

When the UI gains new Chinese text, append the new unique characters to
`fonts/shooter_font_symbols.txt` and re-run both commands; do not hand-edit the
generated `.c` files.

## Images

Store reusable source images and generated display assets in `images/`.

| File | Dimensions and format | Use and source |
| --- | --- | --- |
| [`images/home.jpg`](images/home.jpg) | 3840 × 2160, JPEG | Product hero image embedded in both project README files to foreground AI Passport and its open, maker-oriented identity. |
| [`images/readme-hardware-specs.png`](images/readme-hardware-specs.png) | 2172 × 724, PNG RGBA | Optional technical infographic retained as a reference asset; it is no longer used as the homepage hero. Generated for this repository with the built-in image generation tool on 2026-09-17; the six labels and values were checked against the documented hardware contract. |
| [`images/logo-wordmark.png`](images/logo-wordmark.png) | 1648 × 336, PNG RGBA | Transparent black wordmark extracted from the repository's original `images/logo.png`; embedded in both project README files for light backgrounds. |
| [`images/logo-wordmark-dark.png`](images/logo-wordmark-dark.png) | 1648 × 336, PNG RGBA | White version of the extracted wordmark, used by the README `<picture>` element when GitHub is in dark mode. |
| [`images/shooter_sprites.c`](images/shooter_sprites.c) | 519,364-byte C source, 5,557 lines | Generated battlefield artwork for the lane-shooter application: 23 premultiplied ARGB8888 sprites, 81,272 bytes of pixel data. See [Shooter battlefield sprites](#shooter-battlefield-sprites). |
| [`images/shooter_sprites.h`](images/shooter_sprites.h) | 2,975-byte header, 63 lines | The `extern` list for those sprites plus the four alignment macros the page offsets them by. |
| [`images/shooter_sprites_preview.png`](images/shooter_sprites_preview.png) | 704 × 1892, PNG | 4× contact sheet: every sprite beside the rule that marks its engine draw box. Review artefact; not compiled in. |
| [`images/shooter_battlefield_preview.png`](images/shooter_battlefield_preview.png) | 640 × 480, PNG | 2× mock of the real 320 × 240 battlefield, composed with the geometry the page uses. Review artefact; not compiled in. |

- Use descriptive names and document dimensions, pixel format, conversion steps, and destination.
- Prefer formats suitable for the 240 × 320 RGB565 display and account for Flash and internal RAM.
- Preserve editable sources where licensing permits, and record the source and license.
- Never commit device QR secrets, credentials, or personal data in images.

### Shooter battlefield sprites

The lane-shooter page draws the house, the shooter, both zombie kinds, bullets,
hit effects, and the five weapon icons as bitmap sprites instead of stacked
rectangles, so an 18 × 30 zombie reads as a person at play distance. One script
produces everything:

| Field | Value |
| --- | --- |
| Generator | [`../tools/gen_shooter_sprites.py`](../tools/gen_shooter_sprites.py) — Python standard library only; no image editor or third-party pixel-art pack is involved |
| Command | `python3 tools/gen_shooter_sprites.py`, run from the repository root; it rewrites both generated sources and both previews in one pass |
| Output | 23 `const lv_image_dsc_t` symbols, all named `spr_*`: walk and hit frames for the normal zombie and the giant, one composite per equipped weapon (`spr_player_pistol` … `spr_player_gatling`), the house, the bullet, four effect canvases, the barrel, two pickup cards, and five weapon icons for the shop page |
| Pixel format | ARGB8888 stored premultiplied (`LV_IMAGE_FLAGS_PREMULTIPLIED`), `stride = width * 4`, `LV_COLOR_FORMAT_ARGB8888`, aligned with `LV_ATTRIBUTE_MEM_ALIGN` |
| Flash cost | 81,272 bytes of `const` pixel data plus the descriptors; nothing is copied into RAM, which matters on the no-PSRAM ESP32-C3 |
| Geometry | Canvas sizes are derived in the script from the same expressions as `main/shooter_game.h` (lane box, house box, player box), so artwork and collision boxes cannot drift apart silently |
| Destination | Compiled into the `main` component through `target_sources()` in `main/CMakeLists.txt`, with `assets/images` on its include path; the page code includes `shooter_sprites.h` |
| License | Original artwork created for this repository; no third-party asset is embedded |

**Style.** Each figure is drawn as limbs and ellipses into its own small grid,
then shaded from a three-step ramp per material (highlight, mid, shadow) and
ringed with a one-pixel outline computed from the finished silhouette. The house
keeps the identity colour of the earlier flat art — adobe wall — so that pass
still reads as more detail rather than a new cast. The two figures that did
change were the ones the flat art left abstract:

* The shooter is a special-forces operator, and at 20 × 28 the rank has to come
  from shapes rather than texture: a helmet dome with a brim past the forehead
  and a night-vision plate on it, one bright band of ballistic glass under that
  brim, a plate carrier with a magazine pouch on the belly, and digital-camo
  dither wherever the carrier is not. The coyote carrier is deliberately the
  palest mass on the figure and takes over the job the old pale jacket did — an
  operator dressed the way operators dress is a dark shape on a dark lane.
* The zombies borrow the vocabulary of horror film in general, not of any one
  title: a curved spine that puts the skull forward of the hips instead of on top
  of them, two arms that leave the torso silhouette so the hands are not lost
  against it, a chest that has eaten through its own shirt — ribs, a rot patch,
  dried blood — bare shins under trousers torn at the hem, and an eye reduced to
  a pinpoint in a black socket. Those are genre traits, not a character: nothing
  is traced or copied from an existing game or film, so the artwork stays
  original to this repository.

Layer order is what keeps the corpse readable. The reaching arm is drawn *before*
the chest, so the chest hides its inner half and only the forearm and hand stick
out of the silhouette, while the dragging arm is a narrow torn sleeve laid *over*
the pale torso; two bare limbs of one material merge into a single block, which is
what the first draft of this round did. Skin then takes only a sparse rot dither —
dense mottling reads as static at these sizes, not as decay. Each gun is authored once in its own column grid and used both as the
shop icon and as the weapon in the held composite, so the two can never disagree;
the silhouettes carry the detail that names them — slide and raked grip, full
wooden stock with a turned-down bolt handle, banana magazine under a gas tube,
cooling rings on a deep receiver, three separated barrels on a brass drive hub.
Lengths run 13 columns for the pistol to 23 for the machine gun, which is what
separates the five shop icons at a glance; `GUN_LENGTH` is the single number
behind both the silhouette and the shoulder placement. They are also coloured as
the real objects: `S` is gunmetal — blued or parkerized steel at `94a2b5/555f6f/262c36` —
`W` is walnut, and `N` is the near-black polymer of a modern grip, guard and
magazine body. The near-white steel of the first sprite pass is gone: a tan
carrier and a light gun merge into one mass at play distance, and on a real
firearm only one row faces the sky. The shooter's gloves moved to brown leather
for the same reason — grey gloves sat inside the steel ramp and disappeared into
the receiver they hold. Two finishing passes then
replace the plain ramp on those parts: `shine()` lays a specular row on top of a
steel, polymer or brass part, a second bright row under it, and a shade row above
a dark underside, with the tones defined against that material's own ramp rather
than against white — a highlight equal to the ramp top would flatten a receiver
into one bright block. `grain()` alternates a light streak and a dark groove
through every wooden part, because a single grain tone vanishes on whichever end
of the ramp it lands. Both only recolor cells still carrying their material id,
so neither bleeds into the transparent background nor overwrites a detail already
struck with `mark()`.
The outline ring is written from a snapshot of the silhouette taken before
ringing begins; testing against the canvas while writing in scan order floods the
whole frame and turns every sprite into a dark block.

**Held composites.** `held()` draws the body, then the gun over it, then lays the
`SHOOTER_HANDS` patch — hands and outline together — back on top. The gun has to
be drawn last of the two shapes to hide the seam where the barrel crosses the
chest, but drawing it last would also swallow the hands. Two numbers keep the
composite readable: `GUN_LENGTH` caps how far the stock reaches back, which puts
it at the shooter's shoulder rather than hanging in the air behind him, and the
part coordinates stay within four rows of the barrel line, which puts the whole
gun between his chin and his boots. `HELD_MUZZLE_X` then anchors the finished
silhouette on the engine's bullet column, so the muzzle tip and the spawned
bullet share a row.

**Damage frames are separate images.** A hit flash is a pre-tinted descriptor
rather than runtime recoloring, because LVGL's recolored-image path allocates a
temporary draw buffer for every draw, and the LVGL pool on this page is
deliberately small (`CONFIG_LV_MEM_SIZE_KILOBYTES = 24`). Swapping a frame is
therefore one pointer comparison inside the per-slot write filter. The mix aims at
red, not white: an ashen corpse is already close to white, so a white mix lifted
the near-black contour into the body it is meant to separate and the hit frame
came out as one flat salmon block. `FLASH_KEEP_BELOW` now leaves any pixel under
that luminance untouched, which is what keeps sockets, wounds and the outline
black while everything lit turns red. The player has
no tinted frame at all: a single tinted body could not also carry whichever of
the five guns is equipped, so damage reads as the usual invulnerability blink —
the sprite is hidden every other 100 ms of the window — plus the star effect the
engine already pushes.

**Alignment macros.** A pixel canvas carries no position of its own, so the
header exports the offsets the page applies: `SG_SPR_HELD_BODY_X` (where the body
starts inside a held composite, so the sprite's left edge goes negative to put
that body on `SG_PLAYER_X`), `SG_SPR_MUZZLE_FLASH_X` (the fireball column inside
the flash canvas, lined up on the engine's bullet spawn column), `SG_SPR_FX_HALF`
(half the 24 × 24 effect canvas, for effects centred on their anchor), and
`SG_SPR_SHOP_ICON_H` (the icon row a weapon cell leaves above its name).

**Validation.** After regenerating, open both PNGs: the contact sheet checks each
figure against its draw box, and the battlefield mock checks relative scale and
the muzzle-to-bullet line-up where they actually play. The script fails loudly
instead of emitting clipped artwork — it stops with an error if a gun no longer
fits inside its held composite. Neither preview is compiled in, and neither
replaces on-device review: the panel is a 240 × 320 RGB565 display rotated to a
logical 320 × 240, so colour and motion still have to be judged after flashing.

## Music and sound effects

Store reusable music and sound-effect sources in `music/`.

- Document the source, license, sample rate, bit depth, channels, conversion command, and destination.
- Prefer 16 kHz, 16-bit mono PCM when it matches the current BSP audio path.
- Check Flash and internal-RAM cost before embedding audio; stream or chunk long recordings.
- Do not commit media without redistribution permission.

## Battery profiles

[`battery/wanli-500mah-profile2-xil40x-20261020.txt`](battery/wanli-500mah-profile2-xil40x-20261020.txt)
contains the supplied CW2017 profile for the Wanli New Energy 500 mAh cell
(profile2, XIL40X, 2026-10-20). It is an unchanged copy of the project-supplied
file, retained at the maintainer's request for this firmware update. Its
original filename is recorded in the paired Chinese document. No separate
license was included in the supplied file.

The format is 80 lines of two hexadecimal digits, one byte per line in register
order. The BSP embeds those bytes in `components/bsp/src/bsp_battery.c`; the
host gate checks the source file and initializer for an exact match. Text-file
SHA-256: `7ea96eba4634f4495a37c25ffacd54c1deaa0693b162c892d671a2ba68460919`.
Decoded 80-byte SHA-256:
`fa7365671093ef449c5bdcfb4adb279e3d275f888109f50b6b2f21e9b96220d5`.
This is a fuel-gauge profile, not a charging configuration or a generic profile
for every 500 mAh cell; see the [hardware guide](../docs/hardware-design/AI_HARDWARE_DEVELOPMENT_GUIDE.md#9-cw2017-fuel-gauge).
