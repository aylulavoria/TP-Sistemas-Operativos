#!/bin/bash

path_proceso_inicial="./ES3_2.prc"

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

# Kernel Memory
open_xterm "KERNEL MEMORY" \
    "./kernel_memory/bin/kernel_memory ./config/ESTABILIDAD/kernelMemory.config" \
    "10+10"

sleep 1

# # Kernel Scheduler
# open_xterm "KERNEL SCHEDULER" \
#     "./kernel_scheduler/bin/kernel_scheduler ./config/ESTABILIDAD/kernelScheduler.config $path_proceso_inicial" \
#     "50+50"

# sleep 1

# Kernel Scheduler ejecutado bajo Valgrind
open_xterm "KERNEL SCHEDULER - VALGRIND" \
    "valgrind \
        --tool=memcheck \
        --leak-check=full \
        --show-leak-kinds=all \
        --track-origins=yes \
        --num-callers=30 \
        --error-exitcode=99 \
        --log-file=/tmp/valgrind-scheduler.log \
        ./kernel_scheduler/bin/kernel_scheduler \
        ./config/ESTABILIDAD/kernelScheduler.config \
        $path_proceso_inicial;
     codigo=\$?;
     echo;
     echo \"SCHEDULER FINALIZÓ CON CÓDIGO \$codigo\";
     echo \"Informe: /tmp/valgrind-scheduler.log\"" \
    "50+50"

sleep 3

# Memory Stick 1: 16 bytes
open_xterm "MEMORY STICK 1 - 1024" \
    "./memory_stick/bin/memory_stick ./config/ESTABILIDAD/memoryStick1.config 1024" \
    "90+90"

sleep 1

# Memory Stick 2: 16 bytes
open_xterm "MEMORY STICK 2 - 1024" \
    "./memory_stick/bin/memory_stick ./config/ESTABILIDAD/memoryStick2.config 1024" \
    "130+130"

sleep 1

# Memory Stick 3: 32 bytes
open_xterm "MEMORY STICK 3 - 1024" \
    "./memory_stick/bin/memory_stick ./config/ESTABILIDAD/memoryStick3.config 1024" \
    "170+170"

sleep 1

# Memory Stick 4: 64 bytes
open_xterm "MEMORY STICK 4 - 1024" \
    "./memory_stick/bin/memory_stick ./config/ESTABILIDAD/memoryStick4.config 1024" \
    "210+210"

sleep 1

# Swap
open_xterm "SWAP" \
    "./swap/bin/swap ./config/ESTABILIDAD/swap.config" \
    "250+250"

sleep 1

# Interfaces de IO necesarias para PMP.prc
open_xterm "IO SLEEP" \
    "./io/bin/io ./config/ESTABILIDAD/io.config SLEEP" \
    "290+290"

sleep 1

open_xterm "IO STDIN" \
    "./io/bin/io ./config/ESTABILIDAD/io.config STDIN" \
    "330+330"

sleep 1

open_xterm "IO STDOUT" \
    "./io/bin/io ./config/ESTABILIDAD/io.config STDOUT" \
    "370+370"

sleep 1

# La CPU se inicia al final, cuando todos los módulos ya están conectados.
open_xterm "CPU 100" \
    "./cpu/bin/cpu ./config/ESTABILIDAD/cpu.config 100" \
    "410+410"