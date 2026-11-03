#!/usr/bin/env bash
# SourisGSR — AppImage Builder script
# Creates a portable AppDir and generates SourisGSR-x86_64.AppImage
# License: GPL-3.0-only
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(dirname "$SCRIPT_DIR")"
BUILD_DIR="${BUILD_DIR:-/tmp/sgsr-appimage-build}"
APPDIR="${BUILD_DIR}/SourisGSR.AppDir"
OUT_DIR="${REPO_ROOT}/dist"

echo "==> Construyendo SourisGSR AppDir en: $APPDIR"

rm -rf "$APPDIR"
mkdir -p "$APPDIR/usr/bin"
mkdir -p "$APPDIR/usr/lib"
mkdir -p "$APPDIR/usr/share/icons/hicolor/128x128/apps"
mkdir -p "$APPDIR/usr/share/applications"
mkdir -p "$OUT_DIR"

# 1. Asegurar compilación de core (sgsr, sgsr-kms-server, libsouris_gsr)
echo "==> Compilando core de SourisGSR..."
meson setup /tmp/sgsr-build "$REPO_ROOT/core" --buildtype=release || true
ninja -C /tmp/sgsr-build

# Copiar binarios del core
cp -f /tmp/sgsr-build/sgsr "$APPDIR/usr/bin/"
cp -f /tmp/sgsr-build/sgsr-kms-server "$APPDIR/usr/bin/"
cp -f /tmp/sgsr-build/libsouris_gsr.so* "$APPDIR/usr/lib/" || true

# 2. Asegurar compilación de la app Tauri
echo "==> Compilando SourisGSR App (Tauri v2)..."
mkdir -p /tmp/sgsr-native
cp -f /tmp/sgsr-build/libsouris_gsr.a /tmp/sgsr-native/
SOURIS_GSR_LIB_DIR=/tmp/sgsr-native cargo build --release --offline --manifest-path "$REPO_ROOT/app/Cargo.toml" || \
SOURIS_GSR_LIB_DIR=/tmp/sgsr-native cargo build --offline --manifest-path "$REPO_ROOT/app/Cargo.toml"

# Copiar ejecutable de la app
if [[ -f "$REPO_ROOT/app/target/release/souris-gsr-app" ]]; then
    cp -f "$REPO_ROOT/app/target/release/souris-gsr-app" "$APPDIR/usr/bin/sourisgsr"
else
    cp -f "$REPO_ROOT/app/target/debug/souris-gsr-app" "$APPDIR/usr/bin/sourisgsr"
fi

# 3. Desktop entry e iconos
cp -f "$REPO_ROOT/overlay/icons/hicolor/128x128/apps/sourisgsr.png" "$APPDIR/usr/share/icons/hicolor/128x128/apps/"
cp -f "$REPO_ROOT/overlay/icons/hicolor/128x128/apps/sourisgsr.png" "$APPDIR/sourisgsr.png"

cat > "$APPDIR/sourisgsr.desktop" << 'EOF'
[Desktop Entry]
Type=Application
Name=SourisGSR
GenericName=Screen Recorder & Replay Clipper
Comment=ShadowPlay and Medal.tv alternative for Linux Wayland and Windows
Exec=sourisgsr %U
Icon=sourisgsr
Categories=AudioVideo;Recorder;Game;
Terminal=false
StartupNotify=true
EOF

cp -f "$APPDIR/sourisgsr.desktop" "$APPDIR/usr/share/applications/"

# 4. AppRun entrypoint
cat > "$APPDIR/AppRun" << 'EOF'
#!/usr/bin/env bash
HERE="$(dirname "$(readlink -f "${0}")")"
export PATH="${HERE}/usr/bin:${PATH}"
export LD_LIBRARY_PATH="${HERE}/usr/lib:${LD_LIBRARY_PATH:-}"
export XDG_DATA_DIRS="${HERE}/usr/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}"

# Autopreparar binario KMS en copia de usuario para evitar problemas de polkit
USER_KMS_DIR="${HOME}/.local/share/sourisgsr/bin"
mkdir -p "${USER_KMS_DIR}"
if [[ ! -f "${USER_KMS_DIR}/sgsr-kms-server" || "${HERE}/usr/bin/sgsr-kms-server" -nt "${USER_KMS_DIR}/sgsr-kms-server" ]]; then
    cp -f "${HERE}/usr/bin/sgsr-kms-server" "${USER_KMS_DIR}/sgsr-kms-server"
    chmod 755 "${USER_KMS_DIR}/sgsr-kms-server"
fi

exec "${HERE}/usr/bin/sourisgsr" "$@"
EOF

chmod +x "$APPDIR/AppRun"
chmod +x "$APPDIR/usr/bin/"*

echo "✓ AppDir preparado exitosamente en: $APPDIR"

# 5. Generar AppImage si appimagetool está disponible
if command -v appimagetool &>/dev/null; then
    echo "==> Empaquetando con appimagetool..."
    ARCH=x86_64 appimagetool "$APPDIR" "$OUT_DIR/SourisGSR-x86_64.AppImage"
    echo "✓ AppImage generado en: $OUT_DIR/SourisGSR-x86_64.AppImage"
else
    echo "Info: 'appimagetool' no instalado. El AppDir portable está listo en $APPDIR."
    echo "Para convertirlo a .AppImage en cualquier momento ejecuta:"
    echo "  ARCH=x86_64 appimagetool $APPDIR dist/SourisGSR-x86_64.AppImage"
fi

