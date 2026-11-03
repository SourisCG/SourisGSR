#!/usr/bin/env bash
# SourisGSR - Setup KMS direct capture permissions (one-time setup via polkit pkexec)
# License: GPL-3.0-only
set -euo pipefail

echo "==> SourisGSR: Configuración de permisos de captura KMS"

SETCAP_BIN=""
for p in /usr/sbin/setcap /usr/bin/setcap; do
    if [[ -x "$p" ]]; then
        SETCAP_BIN="$p"
        break
    fi
done

if [[ -z "$SETCAP_BIN" ]]; then
    echo "Error: 'setcap' no encontrado en el sistema." >&2
    exit 1
fi

PKEXEC_BIN="$(command -v pkexec || true)"
if [[ -z "$PKEXEC_BIN" ]]; then
    echo "Error: 'pkexec' no encontrado. Asegúrate de tener polkit instalado." >&2
    exit 1
fi

# Detectar binario objetivo
CANDIDATES=(
    "$HOME/.local/share/sourisgsr/bin/sgsr-kms-server"
    "/usr/local/bin/sgsr-kms-server"
    "/usr/bin/sgsr-kms-server"
    "$(dirname "$0")/../build/sgsr-kms-server"
    "$(dirname "$0")/../core/sgsr-kms-server"
    "/tmp/sgsr-build/sgsr-kms-server"
)

TARGET_BIN=""
if [[ $# -ge 1 && -f "$1" ]]; then
    TARGET_BIN="$(realpath "$1")"
else
    for c in "${CANDIDATES[@]}"; do
        if [[ -f "$c" ]]; then
            TARGET_BIN="$(realpath "$c")"
            break
        fi
    done
fi

if [[ -z "$TARGET_BIN" ]]; then
    # Si es entorno de usuario AppImage o no instalado aún, crear directorio local
    USER_BIN_DIR="$HOME/.local/share/sourisgsr/bin"
    mkdir -p "$USER_BIN_DIR"
    TARGET_BIN="$USER_BIN_DIR/sgsr-kms-server"
    echo "Aviso: No se encontró un binario instalado; se preparará para: $TARGET_BIN"
    # Si existe en build, copiarlo
    for b in "/tmp/sgsr-build/sgsr-kms-server" "$(dirname "$0")/../build/sgsr-kms-server"; do
        if [[ -f "$b" ]]; then
            cp -f "$b" "$TARGET_BIN"
            chmod 755 "$TARGET_BIN"
            break
        fi
    done
fi

if [[ ! -f "$TARGET_BIN" ]]; then
    echo "Error: No se encontró el binario sgsr-kms-server. Compila primero el proyecto con Meson/Ninja." >&2
    exit 1
fi

# Comprobar si ya tiene cap_sys_admin+ep
GETCAP_BIN="$(command -v getcap || true)"
if [[ -n "$GETCAP_BIN" ]]; then
    CURRENT_CAPS="$("$GETCAP_BIN" "$TARGET_BIN" 2>/dev/null || true)"
    if [[ "$CURRENT_CAPS" =~ cap_sys_admin.*ep ]]; then
        echo "✓ $TARGET_BIN ya posee 'cap_sys_admin+ep'. No se requiere elevación."
        exit 0
    fi
fi

echo "Solicitando autorización una sola vez mediante polkit (pkexec) para $TARGET_BIN..."
"$PKEXEC_BIN" "$SETCAP_BIN" cap_sys_admin+ep "$TARGET_BIN"

if [[ -n "$GETCAP_BIN" ]]; then
    NEW_CAPS="$("$GETCAP_BIN" "$TARGET_BIN" 2>/dev/null || true)"
    echo "Permisos configurados exitosamente: $NEW_CAPS"
else
    echo "Permisos configurados exitosamente en $TARGET_BIN"
fi

echo "✓ Listo. Las grabaciones KMS ya no requerirán contraseña."

