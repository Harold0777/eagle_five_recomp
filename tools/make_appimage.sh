#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"

# ARCH: x86_64 (default on x86-64 hosts) or aarch64 (default on arm64 hosts).
# BUILD_DIR: build tree to use (default: build-appimage, or build-appimage-aarch64).
# SKIP_BUILD=1: do not configure/compile, only install an existing BUILD_DIR.
ARCH="${ARCH:-$(uname -m)}"
case "$ARCH" in
  x86_64|aarch64) ;;
  arm64) ARCH=aarch64 ;;
  *) echo "ARCH desconhecida: $ARCH (use x86_64 ou aarch64)"; exit 1 ;;
esac
export ARCH
if [ -n "${BUILD_DIR:-}" ]; then BUILD="$BUILD_DIR"
elif [ "$ARCH" = x86_64 ]; then BUILD="$ROOT/build-appimage"
else BUILD="$ROOT/build-appimage-$ARCH"; fi
APPDIR="$ROOT/AppDir"
LINUXDEPLOY="$ROOT/linuxdeploy-$ARCH.AppImage"

if [ "${SKIP_BUILD:-0}" = 1 ]; then
  [ -x "$BUILD/ac5" ] || { echo "SKIP_BUILD=1 mas $BUILD/ac5 nao existe"; exit 1; }
else
  cmake -S "$ROOT" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
  cmake --build "$BUILD" -j"$(nproc)"
fi

rm -rf "$APPDIR"
DESTDIR="$APPDIR" cmake --install "$BUILD" --prefix /usr

install -Dm644 "$ROOT/tools/ac5_settings.default.ini" \
  "$APPDIR/usr/share/eagle_five/ac5_settings.default.ini"
install -Dm755 "$ROOT/tools/make_image.py" \
  "$APPDIR/usr/share/eagle_five/tools/make_image.py"
install -Dm644 "$ROOT/tools/ps2recomp/elf.py" \
  "$APPDIR/usr/share/eagle_five/tools/ps2recomp/elf.py"
if [ -f "$ROOT/tools/ac5_pipelines.keys" ]; then
  install -Dm644 "$ROOT/tools/ac5_pipelines.keys" \
    "$APPDIR/usr/share/eagle_five/ac5_pipelines.keys"
fi

mkdir -p "$ROOT/packaging"

cat > "$ROOT/packaging/eagle_five.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=Eagle Five
Comment=Ace Combat 5 - Linux recomp
Exec=ac5
Icon=eagle_five
Categories=Game;
Terminal=false
EOF

cat > "$ROOT/packaging/AppRun" <<'EOF'
#!/usr/bin/env bash
HERE="$(dirname "$(readlink -f "$0")")"
REPO_ROOT="$(cd "$HERE/.." && pwd)"
export PATH="$HERE/usr/bin:$PATH"
export LD_LIBRARY_PATH="$HERE/usr/lib:${LD_LIBRARY_PATH:-}"

HAS_DISC=0
HAS_DATA=0
DATA_ARG=""
PREV=""
for arg in "$@"; do
    if [ "$PREV" = "--data" ]; then
        DATA_ARG="$arg"
        PREV=""
        continue
    fi
    case "$arg" in
        --disc|--disc=*) HAS_DISC=1 ;;
        --data) HAS_DATA=1; PREV="--data" ;;
        --data=*) HAS_DATA=1; DATA_ARG="${arg#--data=}" ;;
    esac
done

if [ -n "$DATA_ARG" ]; then
    mkdir -p "$DATA_ARG"
    DATA="$(cd "$DATA_ARG" && pwd)"
else
    DATA="${RECOMPLAUNCHER_DATA:-${XDG_DATA_HOME:-$HOME/.local/share}/eagle_five}"
    mkdir -p "$DATA"
fi

if [ -d "$HERE/usr/share/eagle_five" ]; then
    SHARE="$HERE/usr/share/eagle_five"
    SHADERS_SRC="$SHARE/shaders"
    CONFIG_SRC="$SHARE/config"
    INI_SRC="$SHARE/ac5_settings.default.ini"
    KEYS_SRC="$SHARE/ac5_pipelines.keys"
    LAUNCHER="$SHARE/tools/ac5_launcher.py"
    MAKE_IMAGE="$SHARE/tools/make_image.py"
else
    SHADERS_SRC="$REPO_ROOT/shaders"
    CONFIG_SRC="$REPO_ROOT/config"
    INI_SRC="$REPO_ROOT/tools/ac5_settings.default.ini"
    KEYS_SRC="$REPO_ROOT/tools/ac5_pipelines.keys"
    LAUNCHER="$REPO_ROOT/tools/ac5_launcher.py"
    MAKE_IMAGE="$REPO_ROOT/tools/make_image.py"
fi

[ -d "$SHADERS_SRC" ] && ln -sfn "$SHADERS_SRC" "$DATA/shaders"
[ -d "$DATA/config" ] || [ ! -d "$CONFIG_SRC" ] || cp -r "$CONFIG_SRC" "$DATA/config"
[ -f "$DATA/ac5_settings.ini" ] || [ ! -f "$INI_SRC" ] || cp "$INI_SRC" "$DATA/ac5_settings.ini"
[ -f "$DATA/ac5_pipelines.keys" ] || [ ! -f "$KEYS_SRC" ] || cp "$KEYS_SRC" "$DATA/ac5_pipelines.keys"

if [ "$HAS_DATA" -eq 0 ]; then
    cd "$DATA"
fi
AC5_BIN="$HERE/usr/bin/ac5"
[ -x "$AC5_BIN" ] || AC5_BIN="$REPO_ROOT/build/ac5"
export AC5_BIN
export PS2_SETTINGS_FILE="$DATA/ac5_settings.ini"

launch_direct() {
    local extra=()
    [ "$HAS_DATA" -eq 0 ] && extra+=(--data "$DATA")
    if [ "$HAS_DISC" -eq 0 ]; then
        ISO=""
        [ -f "$DATA/iso_path.txt" ] && ISO="$(cat "$DATA/iso_path.txt")"
        if [ -n "$ISO" ] && [ -f "$ISO" ]; then
            extra+=(--disc "$ISO")
        fi
    fi
    exec "$AC5_BIN" "${extra[@]}" "$@"
}

# Chamada pelo RecompLauncher ou com --disc na CLI: inicia o jogo direto
if [ "$HAS_DISC" -eq 1 ] || [ -n "${RECOMPLAUNCHER_DATA:-}" ]; then
    launch_direct "$@"
fi

MISSING=""
if [ ! -f "$LAUNCHER" ]; then
    MISSING="${MISSING}- Script do launcher (ac5_launcher.py)\n"
fi
if ! command -v python3 >/dev/null 2>&1; then
    MISSING="${MISSING}- Python 3 (python3)\n- Binding Qt6 para Python (PySide6 ou PyQt6)\n"
else
    if ! python3 -c "import PySide6" >/dev/null 2>&1 && \
       ! python3 -c "import PyQt6" >/dev/null 2>&1; then
        MISSING="${MISSING}- Binding Qt6 para Python (PySide6 ou PyQt6)\n"
    fi
fi

# Tudo presente: abre o launcher normalmente
if [ -z "$MISSING" ]; then
    exec python3 "$LAUNCHER" "$@"
fi

# Faltam componentes: mostra o que falta e oferece iniciar o jogo direto
MSG="$(printf 'Não foi possível abrir o launcher porque faltam os seguintes componentes:\n\n%b\nDeseja iniciar o jogo diretamente sem o launcher?' "$MISSING")"

if command -v kdialog >/dev/null 2>&1; then
    kdialog --title "Eagle Five - Launcher indisponível" \
            --yes-label "Iniciar jogo direto" \
            --no-label "Cancelar" \
            --warningyesno "$MSG"
    [ "$?" -eq 0 ] || exit 0
    launch_direct "$@"
elif command -v zenity >/dev/null 2>&1; then
    zenity --question \
           --title="Eagle Five - Launcher indisponível" \
           --ok-label="Iniciar jogo direto" \
           --cancel-label="Cancelar" \
           --text="$MSG"
    [ "$?" -eq 0 ] || exit 0
    launch_direct "$@"
elif [ -t 0 ]; then
    printf '%s\n\n[S/n]: ' "$MSG"
    read -r ans
    case "$ans" in
        [nN]*) exit 0 ;;
        *) launch_direct "$@" ;;
    esac
else
    printf '%s\nIniciando jogo diretamente...\n' "$MSG" >&2
    launch_direct "$@"
fi
EOF
chmod +x "$ROOT/packaging/AppRun"

if [ ! -x "$LINUXDEPLOY" ]; then
  curl -L -o "$LINUXDEPLOY" \
    "https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-$ARCH.AppImage"
  chmod +x "$LINUXDEPLOY"
fi

cd "$ROOT"
export OUTPUT="EagleFive-$ARCH.AppImage"
LD="$LINUXDEPLOY --appimage-extract-and-run"
if [ -x "$ROOT/linuxdeploy-root/usr/bin/linuxdeploy" ]; then
  LD="$ROOT/linuxdeploy-root/usr/bin/linuxdeploy"
  export PATH="$ROOT/linuxdeploy-root/usr/bin:$PATH"
  export APPIMAGE_EXTRACT_AND_RUN=1
fi
python3 -c '
import json, sys
src, dst, prog = sys.argv[1], sys.argv[2], sys.argv[3]
with open(src, encoding="utf-8") as f:
    data = json.load(f)
data.setdefault("start", {})["program"] = [prog]
with open(dst, "w", encoding="utf-8") as f:
    json.dump(data, f, indent=2)
    f.write("\n")
' "$ROOT/recomplauncher.json" "$APPDIR/recomplauncher.json" "$OUTPUT"
$LD \
  --appdir "$APPDIR" \
  --exclude-library "libvulkan*" \
  --executable "$APPDIR/usr/bin/ac5" \
  --desktop-file "$ROOT/packaging/eagle_five.desktop" \
  --icon-file "$ROOT/packaging/eagle_five.png" \
  --custom-apprun "$ROOT/packaging/AppRun" \
--output appimage

echo "Gerado: $ROOT/$OUTPUT"
