#!/bin/bash

path_proceso_inicial="./PLANI_MEM.prc"

# Cierra terminales de una ejecución anterior.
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
    "./kernel_memory/bin/kernel_memory ./config/MEMORIA/kernelMemory.config" \
    "10+10"

sleep 1

open_xterm "KERNEL SCHEDULER" \
    "./kernel_scheduler/bin/kernel_scheduler ./config/MEMORIA/kernelScheduler.config $path_proceso_inicial" \
    "70+70"

sleep 1

open_xterm "MEMORY STICK 16" \
    "./memory_stick/bin/memory_stick ./config/MEMORIA/memoryStick_1.config 16" \
    "130+130"

sleep 1

open_xterm "MEMORY STICK 32" \
    "./memory_stick/bin/memory_stick ./config/MEMORIA/memoryStick_2.config 32" \
    "190+190"

sleep 1

open_xterm "MEMORY STICK 64" \
    "./memory_stick/bin/memory_stick ./config/MEMORIA/memoryStick_3.config 64" \
    "250+250"

sleep 1

open_xterm "MEMORY STICK 128" \
    "./memory_stick/bin/memory_stick ./config/MEMORIA/memoryStick_4.config 128" \
    "310+310"

sleep 1

open_xterm "CPU 100" \
    "./cpu/bin/cpu ./config/MEMORIA/cpu.config 100" \
    "370+370"

sleep 1

open_xterm "IO SLEEP" \
    "./io/bin/io ./config/MEMORIA/io.config SLEEP" \
    "430+430"

sleep 1

open_xterm "SWAP" \
    "./swap/bin/swap ./config/MEMORIA/swap.config" \
    "490+490"