#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
TOOLCHAIN_DIR="$REPO_ROOT/sdk/toolchain"
CC="$TOOLCHAIN_DIR/arctian-cc"
DG_DIR="$REPO_ROOT/third_party/doomgeneric/doomgeneric"

OUT_ELF="${1:-$REPO_ROOT/build/doom.elf}"
OBJ_DIR="$REPO_ROOT/build/doom_obj"

export PATH="$HOME/arctian-toolchain/host/bin:$PATH"

mkdir -p "$(dirname "$OUT_ELF")" "$OBJ_DIR"

DOOM_SRCS=(
    dummy.c am_map.c doomdef.c doomstat.c dstrings.c d_event.c d_items.c
    d_iwad.c d_loop.c d_main.c d_mode.c d_net.c f_finale.c f_wipe.c
    g_game.c hu_lib.c hu_stuff.c info.c i_cdmus.c i_endoom.c i_joystick.c
    i_scale.c i_sound.c i_system.c i_timer.c memio.c m_argv.c m_bbox.c
    m_cheat.c m_config.c m_controls.c m_fixed.c m_menu.c m_misc.c
    m_random.c p_ceilng.c p_doors.c p_enemy.c p_floor.c p_inter.c
    p_lights.c p_map.c p_maputl.c p_mobj.c p_plats.c p_pspr.c p_saveg.c
    p_setup.c p_sight.c p_spec.c p_switch.c p_telept.c p_tick.c p_user.c
    r_bsp.c r_data.c r_draw.c r_main.c r_plane.c r_segs.c r_sky.c
    r_things.c sha1.c sounds.c statdump.c st_lib.c st_stuff.c s_sound.c
    tables.c v_video.c wi_stuff.c w_checksum.c w_file.c w_main.c w_wad.c
    z_zone.c w_file_stdc.c i_input.c i_video.c doomgeneric.c
)

CFLAGS=(
    -O2
    -Wall -Wno-unused-result -Wno-unused-variable -Wno-unused-but-set-variable
    -Wno-sign-compare -Wno-pointer-sign -Wno-implicit-function-declaration
    -DNORMALUNIX -DLINUX -D_DEFAULT_SOURCE
    -I"$DG_DIR"
)

OBJS=()
echo "[DOOM] Compiling doomgeneric sources (${#DOOM_SRCS[@]} files)..."
for src in "${DOOM_SRCS[@]}"; do
    obj="$OBJ_DIR/${src%.c}.o"
    if [ ! -f "$obj" ] || [ "$DG_DIR/$src" -nt "$obj" ]; then
        "$CC" "${CFLAGS[@]}" -c "$DG_DIR/$src" -o "$obj"
    fi
    OBJS+=("$obj")
done

echo "[DOOM] Compiling doomgeneric_arctian.c..."
"$CC" -O2 -Wall -Wextra -I"$DG_DIR" -c "$SCRIPT_DIR/doomgeneric_arctian.c" -o "$OBJ_DIR/doomgeneric_arctian.o"
OBJS+=("$OBJ_DIR/doomgeneric_arctian.o")

echo "[DOOM] Linking static-PIE ELF64 -> $OUT_ELF..."
"$CC" -O2 -Wl,--gc-sections "${OBJS[@]}" -lm -o "$OUT_ELF"

STRIPPED="${OUT_ELF%.elf}.stripped.elf"
cp -f "$OUT_ELF" "$STRIPPED"
strip --strip-all "$STRIPPED" 2>/dev/null || true

echo "[DOOM] Binary sizes:"
ls -lh "$OUT_ELF" "$STRIPPED"

echo "[DOOM] ELF verification:"
readelf -h "$OUT_ELF" | grep -E 'Class:|Type:|Machine:'
echo "PT_INTERP count: $(readelf -l "$OUT_ELF" | grep -c 'INTERP' || true)"
echo "NEEDED count:    $(readelf -d "$OUT_ELF" | grep -c 'NEEDED' || true)"
echo "TEXTREL count:   $(readelf -d "$OUT_ELF" | grep -c 'TEXTREL' || true)"

echo "[DOOM] Building .wlf package -> $REPO_ROOT/build/wlf/doom.wlf..."
export WLF_KEY="$REPO_ROOT/tools/keys/dev_rsa2048.txt"
mkdir -p "$REPO_ROOT/build/wlf"
bash "$REPO_ROOT/sdk/build.sh" "$SCRIPT_DIR/wlf_launcher" >/dev/null
cp -f "$SCRIPT_DIR/wlf_launcher/doom.wlf" "$REPO_ROOT/build/wlf/doom.wlf"
python3 "$REPO_ROOT/sdk/wlfpack.py" --inspect "$REPO_ROOT/build/wlf/doom.wlf" | grep -E "Ad|Baslik|Tur|Rol|Pencere|Checksum" || true
