#!/usr/bin/env bash
# trust-playground-service.sh - настройка запуска trust-playground (режим по умолчанию -
# узел-исполнитель) как системного сервиса systemd. Идемпотентный; запускается из
# распакованного дистрибутива (рядом с бинарниками поставки), ничего никуда не копирует.
# Использование:
#   sudo ./trust-playground-service.sh [options]
#     --token <t>        Токен узла (64 hex) - обязателен, если в конфиге его ещё нет
#     --playground-url <u> URL балансировщика (default: https://playground.trust-lang.net)
#     --user <u>         Пользователь сервиса (default: trust-playground)
#     --max-parallel <n> Параллельных задач (default: число ядер)
#     --project-dir <p>  Рабочий каталог для trust-lsp (default: /var/lib/trust-playground)
#     --config <p>       Конфиг (default: /etc/trust-playground/trust-playground.conf)
#     --dry-run          Показать план/конфиг/юнит, ничего не меняя (без root)
#     --uninstall        Остановить и удалить сервис (конфиг/каталог - по --keep-data)
#     --keep-data        При удалении НЕ удалять конфиг и рабочий каталог
#     --help             Справка
set -euo pipefail

SERVICE="trust-playground"
PLAYGROUND_URL="https://playground.trust-lang.net"
TOKEN=""
APP_USER="trust-playground"
MAX_PARALLEL="$(nproc)"
SERVICE_WORKDIR="/var/lib/trust-playground"
PROJECT_DIR="$SERVICE_WORKDIR"
CONF="/etc/trust-playground/trust-playground.conf"
UNIT="/etc/systemd/system/${SERVICE}.service"
DRY_RUN=0
DO_UNINSTALL=0
KEEP_DATA=0

err() { echo "error: $*" >&2; }

while [ $# -gt 0 ]; do
    case "$1" in
        --token)          TOKEN="$2"; shift 2 ;;
        --playground-url) PLAYGROUND_URL="$2"; shift 2 ;;
        --user)           APP_USER="$2"; shift 2 ;;
        --max-parallel)   MAX_PARALLEL="$2"; shift 2 ;;
        --project-dir)    PROJECT_DIR="$2"; shift 2 ;;
        --config)         CONF="$2"; shift 2 ;;
        --dry-run)        DRY_RUN=1; shift ;;
        --uninstall)      DO_UNINSTALL=1; shift ;;
        --keep-data)      KEEP_DATA=1; shift ;;
        --help)           sed -n '2,16p' "$0"; exit 0 ;;
        *) err "unknown option: $1"; exit 1 ;;
    esac
done

if [ "$DRY_RUN" -eq 0 ] && [ "$(id -u)" -ne 0 ]; then
    err "run as root (sudo), or use --dry-run"
    exit 1
fi

# -- Удаление: не требует дистрибутива и токена --
if [ "$DO_UNINSTALL" -eq 1 ]; then
    if [ "$DRY_RUN" -eq 1 ]; then
        echo "dry-run: stop and disable ${SERVICE}"
        echo "dry-run: remove unit ${UNIT}"
        if [ "$KEEP_DATA" -eq 1 ]; then
            echo "dry-run: keep config ${CONF} and workdir ${SERVICE_WORKDIR} (--keep-data)"
        else
            echo "dry-run: remove config ${CONF} and workdir ${SERVICE_WORKDIR}"
        fi
        exit 0
    fi
    echo "== uninstalling ${SERVICE} =="
    if systemctl is-active --quiet "$SERVICE" 2>/dev/null; then
        systemctl stop "$SERVICE" || { err "cannot stop $SERVICE"; exit 1; }
    fi
    systemctl disable "$SERVICE" >/dev/null 2>&1 || true
    if [ -f "$UNIT" ]; then
        rm -f "$UNIT"
        systemctl daemon-reload
    fi
    if [ "$KEEP_DATA" -eq 0 ]; then
        rm -f "$CONF"
        rmdir "$(dirname "$CONF")" 2>/dev/null || true
        rm -rf "$SERVICE_WORKDIR"
    fi
    echo "== uninstall done =="
    exit 0
fi

# -- Бинарники поставки: рядом со скриптом (<versioned>/share/playground -> <versioned>/bin) --
SCRIPT_DIR="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
PAYLOAD_DIR="$(cd "$SCRIPT_DIR/../.." && pwd)"
BIN_DIR="$PAYLOAD_DIR/bin"
PG_BIN="$BIN_DIR/trust-playground"
LSP_BIN="$BIN_DIR/trust-lsp"
for _bin in "$PG_BIN" "$LSP_BIN"; do
    if [ ! -x "$_bin" ]; then
        err "distribution executable missing or not executable: $_bin"
        exit 1
    fi
done

# -- Проверка/подготовка конфига --
CONFIG_EXISTS=0
if [ -f "$CONF" ]; then
    CONFIG_EXISTS=1
fi
if [ -n "$TOKEN" ] && ! [[ "$TOKEN" =~ ^[0-9a-fA-F]{64}$ ]]; then
    err "invalid --token: 64 hex characters required"
    exit 1
fi
if [ "$CONFIG_EXISTS" -eq 0 ] && [ -z "$TOKEN" ]; then
    err "--token is required (the config $CONF does not exist yet)"
    exit 1
fi
CONFIG_TEXT=""
if [ "$CONFIG_EXISTS" -eq 0 ]; then
    CONFIG_TEXT="# trust-playground (режим по умолчанию - узел-исполнитель)
worker.playground_url=$PLAYGROUND_URL
worker.token=$TOKEN
worker.lsp_bin=$LSP_BIN
worker.max_parallel=$MAX_PARALLEL
worker.max_memory_mb=512
worker.max_output_kb=2048
worker.job_timeout=30
worker.poll_interval_ms=200
worker.project_dir=$PROJECT_DIR"
else
    if [ -z "$TOKEN" ] && ! grep -Eq '^[[:space:]]*worker\.token=[^[:space:]]+' "$CONF"; then
        err "worker.token is not set in $CONF; pass --token or edit the config"
        exit 1
    fi
fi

# -- Юнит из шаблона поставки --
TEMPLATE="$SCRIPT_DIR/trust-playground.service.in"
if [ ! -f "$TEMPLATE" ]; then
    err "unit template missing: $TEMPLATE"
    exit 1
fi
UNIT_TEXT="$(sed -e "s|@USER@|$APP_USER|g" -e "s|@WORKDIR@|$SERVICE_WORKDIR|g" \
                  -e "s|@BIN@|$PG_BIN|g" -e "s|@CONFIG@|$CONF|g" "$TEMPLATE")"

if [ "$DRY_RUN" -eq 1 ]; then
    echo "dry-run: service=${SERVICE}"
    echo "dry-run: user=${APP_USER}"
    echo "dry-run: bin=${PG_BIN}"
    echo "dry-run: lsp=${LSP_BIN}"
    echo "dry-run: config=${CONF}"
    echo "dry-run: unit=${UNIT}"
    echo "--- config ---"
    if [ "$CONFIG_EXISTS" -eq 1 ]; then
        echo "(existing config kept: ${CONF})"
    else
        echo "$CONFIG_TEXT"
    fi
    echo "--- unit ---"
    echo "$UNIT_TEXT"
    exit 0
fi

# -- Пользователь и рабочие каталоги --
if ! getent group "$APP_USER" >/dev/null 2>&1; then
    addgroup --system "$APP_USER"
fi
if ! id "$APP_USER" >/dev/null 2>&1; then
    adduser --system --no-create-home --home "$SERVICE_WORKDIR" --ingroup "$APP_USER" \
        --gecos "Trust playground service" "$APP_USER" >/dev/null
fi
install -d -m 0750 -o "$APP_USER" -g "$APP_USER" "$SERVICE_WORKDIR" "$PROJECT_DIR"

# -- Конфиг (существующий не перезаписывается) --
if [ "$CONFIG_EXISTS" -eq 0 ]; then
    install -d -m 0755 "$(dirname "$CONF")"
    ( umask 027; printf '%s\n' "$CONFIG_TEXT" > "$CONF" )
    chown "root:$APP_USER" "$CONF"
    chmod 0640 "$CONF"
    echo "config written: $CONF"
else
    chown "root:$APP_USER" "$CONF" 2>/dev/null || true
    chmod 0640 "$CONF" 2>/dev/null || true
    echo "config already present: $CONF"
fi

# -- systemd --
if ! command -v systemctl >/dev/null 2>&1; then
    err "systemctl not found: systemd is required to run the service"
    exit 1
fi
printf '%s\n' "$UNIT_TEXT" > "$UNIT"
chmod 0644 "$UNIT"
systemctl daemon-reload
systemctl enable "$SERVICE" >/dev/null 2>&1 || true
if ! systemctl restart "$SERVICE"; then
    err "systemctl restart $SERVICE failed (see 'systemctl status $SERVICE')"
    exit 1
fi
echo "Done. Service: ${SERVICE} (unit ${UNIT}, config ${CONF})."
echo "Logs: journalctl -u ${SERVICE} -f"
echo "Remove: sudo $0 --uninstall [--keep-data]"

