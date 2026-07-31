#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
CONFIG_DIR="$SCRIPT_DIR/config"

if [[ ! -d "$CONFIG_DIR" ]]; then
    echo "Error: no se encontro la carpeta de configuracion: $CONFIG_DIR" >&2
    exit 1
fi

validar_ip() {
    local ip="$1"
    local parte
    local -a partes

    IFS='.' read -r -a partes <<< "$ip"
    [[ ${#partes[@]} -eq 4 ]] || return 1

    for parte in "${partes[@]}"; do
        [[ "$parte" =~ ^[0-9]{1,3}$ ]] || return 1
        ((10#$parte <= 255)) || return 1
    done
}

pedir_ip() {
    local nombre="$1"
    local valor

    while true; do
        printf 'IP de %s (Enter para no modificar): ' "$nombre" >&2
        IFS= read -r valor

        if [[ -z "$valor" ]] || validar_ip "$valor"; then
            printf '%s' "$valor"
            return
        fi

        echo "La IP ingresada no es valida. Ejemplo: 192.168.1.10" >&2
    done
}

actualizar_clave() {
    local archivo="$1"
    local clave="$2"
    local ip="$3"

    [[ -n "$ip" ]] || return

    sed -i -E "s|^([[:space:]]*${clave}[[:space:]]*=[[:space:]]*).*$|\\1${ip}|" "$archivo"
}

mapfile -t escenarios < <(find "$CONFIG_DIR" -mindepth 1 -maxdepth 1 -type d -printf '%f\n' | sort)

if [[ ${#escenarios[@]} -eq 0 ]]; then
    echo "Error: no se encontraron subcarpetas dentro de $CONFIG_DIR" >&2
    exit 1
fi

echo "Seleccione los configs que desea actualizar:"
echo "  0) Todos"
for i in "${!escenarios[@]}"; do
    printf '  %d) %s\n' "$((i + 1))" "${escenarios[$i]}"
done

while true; do
    printf 'Opcion: '
    IFS= read -r opcion
    if [[ "$opcion" =~ ^[0-9]+$ ]] && ((opcion >= 0 && opcion <= ${#escenarios[@]})); then
        break
    fi
    echo "Opcion invalida."
done

if ((opcion == 0)); then
    directorios=("$CONFIG_DIR"/*)
else
    directorios=("$CONFIG_DIR/${escenarios[$((opcion - 1))]}")
fi

echo
ip_km="$(pedir_ip "Kernel Memory")"
ip_ks="$(pedir_ip "Kernel Scheduler")"
ip_ms="$(pedir_ip "Memory Stick")"

if [[ -z "$ip_km" && -z "$ip_ks" && -z "$ip_ms" ]]; then
    echo "No se ingreso ninguna IP. No se realizaron cambios."
    exit 0
fi

archivos_modificados=0
while IFS= read -r -d '' archivo; do
    antes="$(<"$archivo")"

    actualizar_clave "$archivo" "IP_KM" "$ip_km"
    actualizar_clave "$archivo" "IP_KERNEL_MEMORY" "$ip_km"
    actualizar_clave "$archivo" "IP_KS" "$ip_ks"
    actualizar_clave "$archivo" "IP_MS" "$ip_ms"

    despues="$(<"$archivo")"
    if [[ "$antes" != "$despues" ]]; then
        printf 'Actualizado: %s\n' "${archivo#"$SCRIPT_DIR/"}"
        ((archivos_modificados += 1))
    fi
done < <(find "${directorios[@]}" -type f -name '*.config' -print0)

echo
echo "Listo: se actualizaron $archivos_modificados archivo(s)."
