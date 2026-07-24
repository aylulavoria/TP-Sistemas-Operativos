#!/bin/bash

path_proceso_inicial="./PHP.prc"

# Cierra las terminales de una ejecución anterior.
pkill xterm 2>/dev/null

run_make() {
    local modulo="$1"
    local directorio="$2"

    echo "Compilando $modulo..."

    make -C "$directorio" clean >/dev/null 2>&1

    if ! make -C "$directorio"; then
        echo "ERROR: falló la compilación de $modulo"
        exit 1
    fi

    echo "$modulo compilado correctamente"
}

open_xterm() {
    local titulo="$1"
    local comando="$2"
    local posicion="$3"

    xterm \
        -T "$titulo" \
        -hold \
        -geometry "80x24+$posicion" \
        -e bash -c "$comando" &
}

# Compilación
run_make "utils"            "./utils"
run_make "kernel_memory"    "./kernel_memory"
run_make "kernel_scheduler" "./kernel_scheduler"
run_make "memory_stick"     "./memory_stick"
run_make "cpu"              "./cpu"
run_make "io"               "./io"
run_make "swap"             "./swap"

# Ejecución
open_xterm "KERNEL MEMORY" \
    "./kernel_memory/bin/kernel_memory ./config/PHP/kernelMemory.config" \
    "10+10"

sleep 1

open_xterm "KERNEL SCHEDULER" \
    "./kernel_scheduler/bin/kernel_scheduler ./config/PHP/kernelScheduler.config $path_proceso_inicial" \
    "70+70"

sleep 1

open_xterm "MEMORY STICK 1 - 16" \
    "./memory_stick/bin/memory_stick ./config/PHP/memoryStick_1.config 16" \
    "130+130"

sleep 1

open_xterm "MEMORY STICK 2 - 16" \
    "./memory_stick/bin/memory_stick ./config/PHP/memoryStick_2.config 16" \
    "190+190"

sleep 1

open_xterm "CPU 100" \
    "./cpu/bin/cpu ./config/PHP/cpu.config 100" \
    "250+250"

sleep 1

open_xterm "IO SLEEP" \
    "./io/bin/io ./config/PHP/io.config SLEEP" \
    "310+310"

sleep 1

open_xterm "SWAP" \
    "./swap/bin/swap ./config/PHP/swap.config" \
    "370+370"