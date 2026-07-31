#include "kernel_scheduler.h"
#include "cpu.h"
#include "planificacion.h"
#include "io.h"

void agregar_proceso_a_ready_al_inicio(t_proceso_pcb* pcb);

static bool syscall_libera_cpu(op_code codigo)
{
    switch (codigo)
    {
        case SYSCALL_INIT_PROC:
        case SYSCALL_EXIT:
        case SYSCALL_SLEEP:
        case SYSCALL_STDIN:
        case SYSCALL_STDOUT:
        case SEG_FAULT:
            return true;

        default:
            return false;
    }
}

static void limpiar_desalojo_pendiente(t_cpu* cpu)
{
    cpu->desalojo_pendiente = false;
    cpu->motivo_desalojo = -1;
    cpu->pid_que_desaloja = -1;
    cpu->prioridad_que_desaloja = -1;
}

void *handle_cpu(void *arg)
{
    int socket_cpu = *(int *)arg;
    int cpu_id = recibir_cpu_id(socket_cpu);
    t_cpu *cpu = NULL; // liberar memoria cuando se desconecte
    free(arg);

    cpu = crear_cpu(socket_cpu, cpu_id);    

    if (cpu == NULL) {
        perror("Error al crear CPU");
        close(socket_cpu);
        free(cpu);
        return NULL;
    }

    pthread_cond_signal(&cond_lista_cpu_conectadas);

    while (true)
    {
        // aca iria la logica de operaciones con CPU
        op_code codigo_operacion = recibir_operacion(cpu->socket_cpu);

        /*
        * Si CPU ejecutó una syscall antes de atender la interrupción,
        * no enviará ENVIO_PID. Como estas operaciones liberan o bloquean
        * la CPU, cancelamos el desalojo pendiente.
        */
        if (syscall_libera_cpu(codigo_operacion))
        {
            pthread_mutex_lock(
                &mutex_lista_cpu_conectadas
            );

            if (cpu->desalojo_pendiente)
            {
                log_debug(log_ks, "La syscall %s ganó la carrera con el desalojo del PID<%d>", operacion_to_string(codigo_operacion), cpu->pid_actual);

                limpiar_desalojo_pendiente(cpu);
            }

        pthread_mutex_unlock(&mutex_lista_cpu_conectadas);
        }

        // log_info(log_ks, "## (%d) - Solicitó syscall: %s", cpu->pid_actual, operacion_to_string(codigo_operacion));

        if (codigo_operacion != ENVIO_PID && codigo_operacion != CPUS_DESALOJADAS) {
            log_info(log_ks, "## (%d) - Solicitó syscall: %s", cpu->pid_actual, operacion_to_string(codigo_operacion));
        }

        switch (codigo_operacion)
        {
        case CPUS_DESALOJADAS:
            log_debug(log_ks, "CPU <%d> confirmo el desalojo por compactacion", cpu->cpu_id);
            sem_post(&sem_cpus_desalojadas);
            break;

        case SYSCALL_INIT_PROC:
            t_list *paquete_init_proc = recibir_paquete(cpu->socket_cpu);
            char *path = (char*)list_get(paquete_init_proc, 0);
            int prioridad = *(int *)list_get(paquete_init_proc, 1);

            log_debug(log_ks, "SYSCALL_INIT_PROC: Paquete recibido");

            pthread_mutex_lock(&mutex_cola_exec);
            t_proceso_pcb *proceso_padre = remover_proceso_por_pid(cola_exec, cpu->pid_actual);
            pthread_mutex_unlock(&mutex_cola_exec);

            log_debug(log_ks, "SYSCALL_INIT_PROC: Proceso original removido de la cola");
            
            if (proceso_padre == NULL)
            {
                log_error(log_ks, "Error: No se encontró el proceso con PID %d en la cola de EXEC.", cpu->pid_actual);
                break;
            }

            cancelar_hilo_quantum_si_existe(proceso_padre, "SYSCALL_INIT_PROC");

            // Liberamos la CPU para que el planificador pueda usarla
            pthread_mutex_lock(&mutex_lista_cpu_conectadas);
            cpu->estado = CPU_LIBRE;
            cpu->pid_actual = -1;
            pthread_cond_signal(&cond_lista_cpu_conectadas);
            pthread_mutex_unlock(&mutex_lista_cpu_conectadas);
            log_debug(log_ks, "SYSCALL_INIT_PROC: CPU <%d> liberada", cpu->cpu_id);

            
            pid_t pid_hijo = generar_pid();
            enviar_proceso(conexion_km, pid_hijo, path);
            list_destroy_and_destroy_elements(paquete_init_proc, free);

            log_debug(log_ks, "Esperando confirmacion de Kernel Memory (INICIALIZAR_PROCESO_OK)...");
            sem_wait(&sem_inicializar_proceso);
            log_debug(log_ks, "Recibida confirmacion de Kernel Memory (INICIALIZAR_PROCESO_OK)");

            t_proceso_pcb* pcb_hijo = crear_pcb(pid_hijo, prioridad);

            // Usar la nueva función productora genérica para agregar procesos a ready
            agregar_proceso_a_ready(proceso_padre);
            agregar_proceso_a_ready(pcb_hijo);

            break;
        case SYSCALL_EXIT:
            log_debug(log_ks, "Finaliza el proceso %d - Motivo: EXIT", cpu->pid_actual);
            // Cpu queda libre, liberar el struct del pcb
            //No solo le vamos a mandar a cpu aviso, si no también a km.
            
            pthread_mutex_lock(&mutex_cola_exec);
            t_proceso_pcb *proceso_exit = remover_proceso_por_pid(cola_exec, cpu->pid_actual);
            pthread_mutex_unlock(&mutex_cola_exec);

            if (proceso_exit == NULL)
            {
                log_error(log_ks, "Error: No se encontró el proceso con PID %d en la cola de EXEC.", cpu->pid_actual);
                break;
            }

            cancelar_hilo_quantum_si_existe(proceso_exit, "SYSCALL_EXIT");

            pid_t pid = cpu->pid_actual;
            
            op_code codigo_operacion = FINALIZAR_PROCESO;

            send(conexion_km, &codigo_operacion, sizeof(op_code), 0);
            send(conexion_km, &pid, sizeof(pid_t), 0);

            pthread_mutex_lock(&mutex_lista_cpu_conectadas);
            cpu->estado = CPU_LIBRE;
            cpu->pid_actual = -1;
            pthread_cond_signal(&cond_lista_cpu_conectadas);
            pthread_mutex_unlock(&mutex_lista_cpu_conectadas);

            pthread_mutex_lock(&mutex_cola_exit);
            cambiar_estado_proceso(proceso_exit, EXIT);
            list_add(cola_exit, proceso_exit);
            pthread_mutex_unlock(&mutex_cola_exit);

             log_info(log_ks, "## (%d) finalizó su ejecución con motivo de EXIT", pid);

            break;
        case SYSCALL_SLEEP: {
            t_list *paquete_sleep = recibir_paquete(cpu->socket_cpu);
            int tiempo_sleep = *(int *)list_get(paquete_sleep, 0);
            list_destroy_and_destroy_elements(paquete_sleep, free);

            log_debug(log_ks,"REcibo paquete luego de SYSCALL_SLEEP");
            
            // Guardamos el PID antes de modificar la CPU
            pid_t pid = cpu->pid_actual;

            // Sacar el proceso de la cola de EXEC
            pthread_mutex_lock(&mutex_cola_exec);
            t_proceso_pcb *proceso = remover_proceso_por_pid(cola_exec, pid);
            pthread_mutex_unlock(&mutex_cola_exec);

            if (proceso == NULL)
            {
                log_error(log_ks, "Error: No se encontró el proceso con PID %d en la cola de EXEC.", pid);
                break;
            }

            cancelar_hilo_quantum_si_existe(proceso, "SYSCALL_SLEEP");
            // Actualizar PCB, cambiar estado y mover a la cola de BLOCK
            // la cola de block es gestionada por el planificador de mediano plazo
            pthread_mutex_lock(&mutex_cola_block);
            cambiar_estado_proceso(proceso, BLOCK);
            list_add(cola_block, proceso);
            pthread_mutex_unlock(&mutex_cola_block);

            iniciar_temporizador_timeout(proceso);

            // Liberar la CPU
            pthread_mutex_lock(&mutex_lista_cpu_conectadas);
            cpu->estado = CPU_LIBRE;
            cpu->pid_actual = -1;
            pthread_cond_signal(&cond_lista_cpu_conectadas);
            pthread_mutex_unlock(&mutex_lista_cpu_conectadas);
            log_debug(log_ks, "## CPU ID<%d> liberada.", cpu->cpu_id);

            enviar_proceso_a_io_sleep(pid, tiempo_sleep);

            log_info(log_ks, "PID: %d - Bloqueado por: SLEEP", pid);

            break;
        }
        case SYSCALL_STDOUT: {
            t_list *paquete_stdout = recibir_paquete(cpu->socket_cpu);
            pid_t pid;
            uint32_t direccion_logica = *(uint32_t *)list_get(paquete_stdout, 0);
            uint32_t tamanio = *(uint32_t *)list_get(paquete_stdout, 1);
            list_destroy_and_destroy_elements(paquete_stdout, free);

            pthread_mutex_lock(&mutex_cola_exec);
            t_proceso_pcb *proceso = remover_proceso_por_pid(cola_exec, cpu->pid_actual);
            pthread_mutex_unlock(&mutex_cola_exec);

            if (proceso == NULL)
            {
                log_error(log_ks, "Error: No se encontró el proceso con PID %d en la cola de EXEC.", cpu->pid_actual);
                break;
            }

            cancelar_hilo_quantum_si_existe(proceso, "SYSCALL_STDOUT");

            // proceso->pc = pc_actualizado; // No se recibe el PC actualizado en este syscall
            pthread_mutex_lock(&mutex_cola_block);
            cambiar_estado_proceso(proceso, BLOCK);
            pid = proceso->pid;
            list_add(cola_block, proceso);
            pthread_mutex_unlock(&mutex_cola_block);

            iniciar_temporizador_timeout(proceso);

            pthread_mutex_lock(&mutex_lista_cpu_conectadas);
            cpu->estado = CPU_LIBRE;
            cpu->pid_actual = -1;
            pthread_cond_signal(&cond_lista_cpu_conectadas);
            pthread_mutex_unlock(&mutex_lista_cpu_conectadas);
            log_debug(log_ks, "## CPU ID<%d> liberada.", cpu->cpu_id);

            char *contenido = solicitar_contenido_a_km(conexion_km, proceso->pid, direccion_logica, tamanio);

            if (contenido == NULL) {
                finalizar_proceso_bloqueado_por_error_memoria(pid);
            } else {
                enviar_proceso_a_io_stdout(pid, contenido);
            }

            break;
        }
        case SYSCALL_STDIN: {
            t_list *paquete_stdin = recibir_paquete(cpu->socket_cpu);

            pid_t pid;
            uint32_t direccion_logica = *(uint32_t *)list_get(paquete_stdin, 0);
            uint32_t tamanio = *(uint32_t *)list_get(paquete_stdin, 1);
            
            list_destroy_and_destroy_elements(paquete_stdin, free);

            pthread_mutex_lock(&mutex_cola_exec);
            t_proceso_pcb *proceso = remover_proceso_por_pid(cola_exec, cpu->pid_actual);
            pthread_mutex_unlock(&mutex_cola_exec);

            if (proceso == NULL)
            {
                log_error(log_ks, "Error: No se encontró el proceso con PID %d en la cola de EXEC.", cpu->pid_actual);
                break;
            }

            cancelar_hilo_quantum_si_existe(proceso, "SYSCALL_STDIN");

            pthread_mutex_lock(&mutex_cola_block);
            cambiar_estado_proceso(proceso, BLOCK);
            pid = proceso->pid;
            list_add(cola_block, proceso);
            pthread_mutex_unlock(&mutex_cola_block);

            iniciar_temporizador_timeout(proceso);

            pthread_mutex_lock(&mutex_lista_cpu_conectadas);
            cpu->estado = CPU_LIBRE;
            cpu->pid_actual = -1;
            pthread_cond_signal(&cond_lista_cpu_conectadas);
            pthread_mutex_unlock(&mutex_lista_cpu_conectadas);
            log_debug(log_ks, "## CPU ID<%d> liberada.", cpu->cpu_id);

            enviar_proceso_a_io_stdin(pid, tamanio, direccion_logica);

            break;
        }
        case SYSCALL_MEM_ALLOC:
        { 
            t_list* paquete_mem_alloc = recibir_paquete(cpu->socket_cpu);
            
            pid_t pid = cpu->pid_actual;
            uint32_t id_segmento = *(uint32_t*)list_get(paquete_mem_alloc, 0);
            uint32_t tamanio_segmento = *(uint32_t*)list_get(paquete_mem_alloc, 1);

            // Se recibe el paquete de contexto de ejecución que envía la CPU después de los argumentos.
            // Esto es crucial para limpiar el buffer del socket. De lo contrario, estos datos
            // se leerían en la siguiente iteración como una operación desconocida.
            // t_list* paquete_contexto_ignorado = recibir_paquete(cpu->socket_cpu);
            // list_destroy(paquete_contexto_ignorado);
            list_destroy_and_destroy_elements(paquete_mem_alloc, free); // Liberar memoria del paquete

            pthread_mutex_lock(&mutex_cola_exec);
            t_proceso_pcb* proceso_en_alloc = buscar_proceso_por_id(pid, cola_exec);
            if (proceso_en_alloc != NULL) {
                cancelar_hilo_quantum_si_existe(proceso_en_alloc, "SYSCALL_MEM_ALLOC");
                log_debug(log_ks, "Se cancela el hilo de quantum del proceso en mem_alloc");
            } else {
                log_warning(log_ks, "No se encontró el PID <%d> en EXEC durante SYSCALL_MEM_ALLOC", pid);
            }
            pthread_mutex_unlock(&mutex_cola_exec);

            pthread_mutex_lock(&mutex_mem_alloc);

            t_paquete *paquete_segmento = crear_paquete(CREACION_DE_SEGMENTO);
            agregar_a_paquete(paquete_segmento, &pid, sizeof(int));
            agregar_a_paquete(paquete_segmento, &id_segmento, sizeof(int));
            agregar_a_paquete(paquete_segmento, &tamanio_segmento, sizeof(int));

            enviar_paquete_send_all(paquete_segmento, conexion_km);
            eliminar_paquete(paquete_segmento);

            sem_wait(&sem_creacion_segmento);

            if (strcmp(buffer_respuesta_creacion_segmento, "CREACION_DE_SEGMENTO_OK") == 0) {
                enviar_proceso_a_cpu(cpu->socket_cpu, pid);
                pthread_mutex_unlock(&mutex_mem_alloc); 
                break; 
            } 
            else if (strcmp(buffer_respuesta_creacion_segmento, "DESALOJAR_CPU") == 0) {
                log_info(log_ks, "## Inicio de compactacion");

                pthread_mutex_lock(&mutex_lista_cpu_conectadas);

                t_list* cpus_desalojadas = list_create();
                t_list* procesos_desalojados = list_create();

                // No permitir que una confirmacion vieja satisfaga esta compactacion.
                while (sem_trywait(&sem_cpus_desalojadas) == 0) {
                }

                // La CPU que pidio MEM_ALLOC ya esta detenida esperando esta respuesta.
                // Solo se interrumpe a las demas CPU que realmente estan ejecutando.
                for (int i = 0; i < list_size(lista_cpu_conectadas); i++) {
                    t_cpu* cpu_a_desalojar = list_get(lista_cpu_conectadas, i);

                    if (cpu_a_desalojar == cpu ||
                        cpu_a_desalojar->estado != CPU_OCUPADA ||
                        cpu_a_desalojar->pid_actual == -1) {
                        continue;
                    }

                    op_code interrupcion = DISPARO_COMPACTACION;
                    if (send(cpu_a_desalojar->socket_cpu, &interrupcion, sizeof(op_code), 0) <= 0) {
                        log_error(log_ks, "No se pudo desalojar la CPU <%d> para compactar", cpu_a_desalojar->cpu_id);
                        continue;
                    }

                    list_add(cpus_desalojadas, cpu_a_desalojar);
                }

                // Esta es la barrera: KM no puede compactar hasta que cada CPU
                // haya devuelto su contexto y confirmado el desalojo.
                int cantidad_cpus_a_esperar = list_size(cpus_desalojadas);
                for (int i = 0; i < cantidad_cpus_a_esperar; i++) {
                    sem_wait(&sem_cpus_desalojadas);
                }

                // Recién con las CPU detenidas se actualizan las colas del Scheduler.
                for (int i = 0; i < cantidad_cpus_a_esperar; i++) {
                    t_cpu* cpu_desalojada = list_get(cpus_desalojadas, i);
                    pid_t pid_desalojado = cpu_desalojada->pid_actual;

                    pthread_mutex_lock(&mutex_cola_exec);
                    t_proceso_pcb* proceso_desalojado = remover_proceso_por_pid(cola_exec, pid_desalojado);
                    pthread_mutex_unlock(&mutex_cola_exec);

                    if (proceso_desalojado != NULL) {
                        cancelar_hilo_quantum_si_existe(proceso_desalojado, "COMPACTACION");
                        list_add(procesos_desalojados, proceso_desalojado);
                    } else {
                        log_warning(log_ks, "No se encontro el PID <%d> en EXEC al compactar", pid_desalojado);
                    }
                }

                compactacion_exitosa = false;
                op_code desalojo_ok = DESALOJAR_CPU_OK;
                bool aviso_enviado = send(conexion_km, &desalojo_ok, sizeof(op_code), 0) > 0;

                if (aviso_enviado) {
                    sem_wait(&sem_compactacion_ok);
                }

                bool fallo_compactacion = !aviso_enviado || !compactacion_exitosa;
                bool creacion_exitosa = false;

                // COMPACTACION_OK no implica que el segmento ya exista. Se espera
                // tambien la respuesta final de la creacion solicitada por MEM_ALLOC.
                if (!fallo_compactacion) {
                    sem_wait(&sem_creacion_segmento);
                    creacion_exitosa = strcmp(buffer_respuesta_creacion_segmento,
                                               "CREACION_DE_SEGMENTO_OK") == 0;
                }

                // Los procesos desalojados vuelven al inicio de READY una sola vez.
                while (!list_is_empty(procesos_desalojados)) {
                    t_proceso_pcb* proceso_a_restaurar = list_remove(procesos_desalojados, 0);
                    agregar_proceso_a_ready_al_inicio(proceso_a_restaurar);
                }

                for (int i = 0; i < cantidad_cpus_a_esperar; i++) {
                    t_cpu* cpu_desalojada = list_get(cpus_desalojadas, i);
                    cpu_desalojada->estado = CPU_LIBRE;
                    cpu_desalojada->pid_actual = -1;
                }

                if (!creacion_exitosa) {
                    cpu->estado = CPU_LIBRE;
                    cpu->pid_actual = -1;
                }

                pthread_cond_broadcast(&cond_lista_cpu_conectadas);
                pthread_mutex_unlock(&mutex_lista_cpu_conectadas);

                list_destroy(procesos_desalojados);
                list_destroy(cpus_desalojadas);

                if (creacion_exitosa) {
                    log_info(log_ks, "## Fin de compactacion");
                    desuspender_procesos();
                    enviar_proceso_a_cpu(cpu->socket_cpu, pid);
                } else if (!fallo_compactacion) {
                    log_error(log_ks, "LA CREACION DE SEGMENTO FALLO (EL PROCESO FUE ASESINADO)");
                    finalizar_proceso_bloqueado_por_error_memoria(pid);
                } else {
                    log_error(log_ks, "LA COMPACTACION FALLO");
                }
                
            } else {
                // Caso de fallo en la creación del segmento (proceso asesinado)
                log_error(log_ks, "LA CREACION DE SEGMENTO FALLO (EL PROCESO FUE ASESINADO)");
                
                pthread_mutex_lock(&mutex_lista_cpu_conectadas);
                cpu->estado = CPU_LIBRE;
                cpu->pid_actual = -1;
                pthread_cond_signal(&cond_lista_cpu_conectadas);
                pthread_mutex_unlock(&mutex_lista_cpu_conectadas);
                log_debug(log_ks, "## CPU ID<%d> liberada.", cpu->cpu_id);

                finalizar_proceso_bloqueado_por_error_memoria(pid);
            }

            pthread_mutex_unlock(&mutex_mem_alloc);
            break;
        }
        case SYSCALL_MUTEX_CREATE: {
            t_list* paquete_mutex_create = recibir_paquete(cpu->socket_cpu);
            char* nombre_mutex = (char*)list_get(paquete_mutex_create, 0); // Obtenemos el nombre
            
            crear_mutex(nombre_mutex); // Creamos el mutex (hace strdup internamente)

            // Ahora que ya no lo necesitamos, liberamos el paquete
            list_destroy_and_destroy_elements(paquete_mutex_create, free);

            // Devolvemos el proceso a la CPU para que continúe su ejecución
            enviar_proceso_a_cpu(cpu->socket_cpu, cpu->pid_actual);
            break;
        }
        case SYSCALL_MUTEX_LOCK:
        {
            t_list* paquete_mutex_lock = recibir_paquete(cpu->socket_cpu);


            char* nombre_mutex = (char*)list_get(paquete_mutex_lock, 0);
            
            pid_t pid = cpu->pid_actual;

            pthread_mutex_lock(&mutex_lista_mutex);
            t_mutex* mutex = buscar_mutex(nombre_mutex);

            if (mutex->estado == 0) { // Mutex libre
                mutex->estado = 1; // Se lo adueña
                mutex->pid_proceso = pid;
                pthread_mutex_unlock(&mutex_lista_mutex);

                log_info(log_ks, "## (%d) Toma el Mutex %s", pid, nombre_mutex);

                // Devuelve el proceso a la CPU para que continúe
                enviar_proceso_a_cpu(cpu->socket_cpu, pid);

            } else { // Mutex ocupado, bloquear proceso
                pthread_mutex_lock(&mutex_cola_exec);
                t_proceso_pcb *proceso = remover_proceso_por_pid(cola_exec, pid);
                pthread_mutex_unlock(&mutex_cola_exec);

                if (proceso == NULL) {
                    log_error(log_ks, "Error: No se encontró el PID %d en EXEC para bloquear por mutex.", pid);
                    pthread_mutex_unlock(&mutex_lista_mutex);
                    break;
                }

                cancelar_hilo_quantum_si_existe(proceso, "SYSCALL_MUTEX_LOCK");
                
                cambiar_estado_proceso(proceso, BLOCK);
                list_add(mutex->cola_procesos, proceso);

                // Herencia de Prioridades: el proceso que tiene el mutex hereda la prioridad del que se bloquea
                actualizar_prioridad_proceso(mutex->pid_proceso, proceso->prioridad);
                pthread_mutex_unlock(&mutex_lista_mutex);

                iniciar_temporizador_timeout(proceso);

                log_debug(log_ks, "## (%d) - Intenta tomar Mutex '%s' y se bloquea.", pid, nombre_mutex);

                // Liberar la CPU
                pthread_mutex_lock(&mutex_lista_cpu_conectadas);
                cpu->estado = CPU_LIBRE;
                cpu->pid_actual = -1;
                pthread_cond_signal(&cond_lista_cpu_conectadas);
                pthread_mutex_unlock(&mutex_lista_cpu_conectadas);
            }

            list_destroy_and_destroy_elements(paquete_mutex_lock, free);
            break;
        }
        case SYSCALL_MUTEX_UNLOCK: {
            t_list* paquete_mutex_unlock = recibir_paquete(cpu->socket_cpu);
            char* nombre_mutex = (char*)list_get(paquete_mutex_unlock, 0);

            pid_t pid = cpu->pid_actual;

            pthread_mutex_lock(&mutex_lista_mutex);
            t_mutex* mutex = buscar_mutex(nombre_mutex); 

            if (mutex->pid_proceso != pid) {
                pthread_mutex_unlock(&mutex_lista_mutex);
                log_error(log_ks, "## (%d) - Intenta liberar Mutex '%s' que no le pertenece. Se ignora.", pid, nombre_mutex);
            } else {
                // Restaurar prioridad original si fue heredada
                log_info(log_ks, "## (%d) Libera el Mutex %s", pid, nombre_mutex);
                pthread_mutex_lock(&mutex_cola_exec);
                t_proceso_pcb* proceso_liberador = buscar_proceso_por_id(pid, cola_exec);
                if (proceso_liberador == NULL) {
                    log_error(log_ks,
                              "No se encontro PID %d en EXEC al restaurar prioridad despues de liberar Mutex %s",
                              pid,
                              nombre_mutex);
                } else if (proceso_liberador->prioridad != proceso_liberador->prioridad_original) {

                    int prioridad_anterior = proceso_liberador->prioridad;
                    proceso_liberador->prioridad= proceso_liberador->prioridad_original;
                    log_info(log_ks, "## %d Cambio de prioridad: %d - %d", 
                             proceso_liberador->pid, prioridad_anterior ,proceso_liberador->prioridad);
                  
                }
                pthread_mutex_unlock(&mutex_cola_exec);

                if (!list_is_empty(mutex->cola_procesos)) {
                    t_proceso_pcb* desbloqueado = list_remove(mutex->cola_procesos, 0);
                    mutex->pid_proceso = desbloqueado->pid;
                    log_info(log_ks, "## (%d) Toma el Mutex %s", desbloqueado->pid ,nombre_mutex);
                    cancelar_hilo_timeout_si_existe(desbloqueado, "MUTEX_UNLOCK");
                    agregar_proceso_a_ready(desbloqueado);
                } else {
                    mutex->estado = 0;
                    mutex->pid_proceso = -1;
                }
                pthread_mutex_unlock(&mutex_lista_mutex);
            }
            // El proceso que libera el mutex siempre continúa su ejecución
            enviar_proceso_a_cpu(cpu->socket_cpu, pid);
            list_destroy_and_destroy_elements(paquete_mutex_unlock, free);
            break;
        }
        case SYSCALL_MEM_FREE: {
            t_list *paquete_mem_free = recibir_paquete(socket_cpu);

            pid_t pid = cpu->pid_actual;

            uint32_t id_segmento = *(uint32_t *)list_get(paquete_mem_free, 0);

            list_destroy_and_destroy_elements(paquete_mem_free, free);

            // Envio soli a km
            solicitar_mem_free_a_km(conexion_km, pid, id_segmento);

            sem_wait(&sem_solicitud_mem_free);

            
            if (mem_free_exitoso)
            {
                log_debug(log_ks, "MEM_FREE exitoso, devolviendo el PID <%d> a la CPU <%d>", pid, cpu->cpu_id);

                desuspender_procesos();

                enviar_proceso_a_cpu(cpu->socket_cpu, pid);

                break;
            }
            log_error(log_ks, "MEM_FREE falló para el PID <%d> - Segmento <%u>", pid, id_segmento);
            break;
        }
        case SEG_FAULT: {
            //t_paquete* paquete_seg_fault = recibir_paquete(cpu->socket_cpu);
            
            pid_t pid = cpu->pid_actual;

            pthread_mutex_lock(&mutex_cola_exec);
            t_proceso_pcb* proceso = remover_proceso_por_pid(cola_exec, pid);
            pthread_mutex_unlock(&mutex_cola_exec);

            if (proceso == NULL) {
                log_error(log_ks, "Error: No se encontró el proceso con PID %d en la cola de EXEC.", pid);
                break;
            }

            cancelar_hilo_quantum_si_existe(proceso, "SEG_FAULT");
            op_code codigo_operacion = FINALIZAR_PROCESO;
            send(conexion_km, &codigo_operacion, sizeof(op_code), 0);
            send(conexion_km, &pid, sizeof(pid_t), 0);
            
            pthread_mutex_lock(&mutex_cola_exit);
            cambiar_estado_proceso(proceso, EXIT);
            list_add(cola_exit, proceso);
            pthread_mutex_unlock(&mutex_cola_exit);

            pthread_mutex_lock(&mutex_lista_cpu_conectadas);
            cpu->estado = CPU_LIBRE;
            cpu->pid_actual = -1;
            pthread_cond_signal(&cond_lista_cpu_conectadas);
            pthread_mutex_unlock(&mutex_lista_cpu_conectadas);

            log_debug(log_ks, "CPU informa un SEG_FAULT, finaliza proceso %d ", pid);
            log_info(log_ks, "## (%d) finalizó su ejecución con motivo de SEG_FAULT", pid);
            break;
        }
        case ENVIO_PID:
        {
            pid_t pid_confirmado = -1;

            //cpu envia el pid
            ssize_t bytes_recibidos = recv(cpu->socket_cpu,&pid_confirmado,sizeof(pid_t),MSG_WAITALL);

            if (bytes_recibidos != sizeof(pid_t)) {
                log_error(log_ks, "No se pudo recibir el PID desalojado desde CPU<%d>", cpu->cpu_id);
                break;
            }

            t_proceso_pcb* proceso_desalojado = NULL;
            int motivo_desalojo = ERROR;
            pid_t pid_que_desaloja = -1;
            int prioridad_que_desaloja = -1;

            pthread_mutex_lock(&mutex_lista_cpu_conectadas);

            /*
            * La confirmación solamente es válida si:
            *
            * 1. La CPU sigue ocupada.
            * 2. Scheduler había solicitado un desalojo.
            * 3. CPU confirma el mismo PID que Scheduler conserva
            *    en pid_actual.
            */
            bool confirmacion_valida =
                cpu->estado == CPU_OCUPADA &&
                cpu->desalojo_pendiente &&
                cpu->pid_actual == pid_confirmado;

            if (!confirmacion_valida) {
                log_warning(
                    log_ks,
                    "Confirmación de desalojo inválida: "
                    "CPU<%d>, PID recibido<%d>, PID esperado<%d>, "
                    "pendiente=%s",
                    cpu->cpu_id,
                    pid_confirmado,
                    cpu->pid_actual,
                    cpu->desalojo_pendiente ? "true" : "false"
                );

                pthread_mutex_unlock(&mutex_lista_cpu_conectadas);
                break;
            }

            /*
            * Guardamos estos valores antes de limpiar la CPU.
            */
            motivo_desalojo = cpu->motivo_desalojo;
            pid_que_desaloja = cpu->pid_que_desaloja;
            prioridad_que_desaloja = cpu->prioridad_que_desaloja;

            /*
            * Ahora sí sabemos que CPU se detuvo y guardó el contexto,
            * por lo que podemos retirar el PCB de EXEC.
            */
            pthread_mutex_lock(&mutex_cola_exec);

            proceso_desalojado = remover_proceso_por_pid(cola_exec, pid_confirmado);

            pthread_mutex_unlock(&mutex_cola_exec);

            /*
            * Todavía no liberamos la CPU.
            * desalojo_pendiente permanece true para que ninguna otra
            * operación intente desalojarla mientras actualizamos READY.
            */
            pthread_mutex_unlock(&mutex_lista_cpu_conectadas);

            int prioridad_desalojada = -1;

            if (proceso_desalojado != NULL) {
                prioridad_desalojada = proceso_desalojado->prioridad;

                cancelar_hilo_quantum_si_existe(proceso_desalojado, "Desalojo confirmado por CPU");

                /*
                * Esta llamada debe hacerse sin tener tomado
                * mutex_lista_cpu_conectadas porque puede volver a llamar
                * a chequear_desalojo().
                */
                agregar_proceso_a_ready(proceso_desalojado);
            } else {
                log_error(log_ks, "CPU<%d> confirmó el desalojo del PID<%d>, pero el proceso no estaba en EXEC",cpu->cpu_id, pid_confirmado);
            }

            /*
            * Recién después de actualizar EXEC y READY,dejamos disponible la CPU.
            */
            pthread_mutex_lock(&mutex_lista_cpu_conectadas);

            cpu->estado = CPU_LIBRE;
            cpu->pid_actual = -1;
            cpu->desalojo_pendiente = false;
            cpu->motivo_desalojo = ERROR;
            cpu->pid_que_desaloja = -1;
            cpu->prioridad_que_desaloja = -1;

            pthread_cond_signal(&cond_lista_cpu_conectadas);

            pthread_mutex_unlock(&mutex_lista_cpu_conectadas);

            /*
            * El log obligatorio se escribe después de la confirmación,
            * no cuando se envía la interrupción.
            */
            if (motivo_desalojo == INTERRUPCION_FIN_QUANTUM) {
                log_info(
                    log_ks,
                    "## (%d) - Desalojado por fin de quantum",
                    pid_confirmado
                );
            }
            else if (motivo_desalojo == INTERRUPCION_DESALOJO) {
                log_info(
                    log_ks,
                    "## (%d) Prioridad: %d - Desalojado por cola "
                    "más prioritaria por el proceso %d con prioridad %d",
                    pid_confirmado,
                    prioridad_desalojada,
                    pid_que_desaloja,
                    prioridad_que_desaloja
                );
            }

            break;
        }
        case ERROR:
            log_error(log_ks, "CPU FD %d se desconectó. Terminando handle", socket_cpu);
            return NULL;
        default:
            log_warning(log_ks, "operacion desconocida: %d", codigo_operacion);
            break;
        }
    }

    free(cpu);
}

int recibir_cpu_id(int socket) {
    int cpu_id;
    int tamanio_recibido = recv(socket, &cpu_id, sizeof(int), MSG_WAITALL);
    if (tamanio_recibido > 0) 
    {
        log_debug(log_ks, "cpu_id que me llega: %d", cpu_id);
        return cpu_id;
    }
    else 
    {
        perror("Error al recibir cpu_id");
        return -1;
    }
}

int generar_pid() { 
    pthread_mutex_lock(&mutex_generador_pid);
    pid_t pid = id_proceso_global++;
    pthread_mutex_unlock(&mutex_generador_pid);
    return pid;
}

t_cpu *crear_cpu(int socket_cpu, int cpu_id) {  
    t_cpu* cpu = malloc(sizeof(t_cpu));
    if (cpu == NULL) return NULL;

    cpu->socket_cpu = socket_cpu;
    cpu->estado = CPU_LIBRE;
    cpu->pid_actual = -1;
    cpu->cpu_id = cpu_id;

    cpu->desalojo_pendiente = false;
    cpu->motivo_desalojo = -1;
    cpu->pid_que_desaloja = -1;
    cpu->prioridad_que_desaloja = -1;

    pthread_mutex_lock(&mutex_lista_cpu_conectadas);
    list_add(lista_cpu_conectadas, cpu);
    pthread_mutex_unlock(&mutex_lista_cpu_conectadas);

    log_info(log_ks, "## CPU %d Conectada", cpu->cpu_id);

    return cpu;
}

const char *operacion_to_string(op_code operacion)
{
    switch (operacion)
    {
    case SYSCALL_EXIT:
        return "SYSCALL_EXIT";
    case SYSCALL_SLEEP:
        return "SYSCALL_SLEEP";
    case SYSCALL_STDIN:
        return "SYSCALL_STDIN";
    case SYSCALL_STDOUT:
        return "SYSCALL_STDOUT";
    case INTERRUPCION_FIN_QUANTUM:
        return "INTERRUPCION_FIN_QUANTUM";
    case INTERRUPCION_DESALOJO:
        return "INTERRUPCION_DESALOJO";
    case CPUS_DESALOJADAS:
        return "CPUS_DESALOJADAS";
    case SYSCALL_MUTEX_CREATE:
        return "SYSCALL_MUTEX_CREATE";
    case SYSCALL_MUTEX_LOCK:
        return "SYSCALL_MUTEX_LOCK";
    case SYSCALL_MUTEX_UNLOCK:
        return "SYSCALL_MUTEX_UNLOCK";
    case SYSCALL_INIT_PROC:
        return "SYSCALL_INIT_PROC";
    case SYSCALL_MEM_FREE:
        return "MEM_FREE";
    case SYSCALL_MEM_ALLOC:
        return "MEM_ALLOC";
    case SEG_FAULT:
        return "SEG_FAULT";
    default:
        return "DESCONOCIDO";
    }
}

// REFACTOR: estas funciones de enviar peticiones a IO podrían unificarse en una sola función que reciba el tipo de IO y los parametros necesarios. 
//enviar_peticion_io(tipo_io tipo, ...param restantes)

void enviar_proceso_a_io_sleep(pid_t pid, int tiempo_sleep)
{
    t_peticion_sleep *peticion = malloc(sizeof(t_peticion_sleep));
    peticion->pid = pid;
    peticion->tiempo_sleep = tiempo_sleep;

    pthread_mutex_lock(&mutex_sleep);
    list_add(cola_espera_sleep, peticion);
    // avisamos a algun hilo IO Sleep
    pthread_cond_signal(&cond_sleep);
    pthread_mutex_unlock(&mutex_sleep);

    log_debug(log_ks, "Se envia una peticion de sleep");

    return;
}

void enviar_proceso_a_io_stdout(pid_t pid, char *contenido) 
{
    t_peticion_stdout *peticion = malloc(sizeof(t_peticion_stdout));
    peticion->pid = pid;
    peticion->contenido = contenido;

    pthread_mutex_lock(&mutex_stdout);
    list_add(cola_espera_stdout, peticion);
    pthread_cond_signal(&cond_stdout);
    pthread_mutex_unlock(&mutex_stdout);
    
    return;
}

void enviar_proceso_a_io_stdin(pid_t pid, uint32_t tamanio, uint32_t direccion_logica) {
    t_peticion_stdin *peticion = malloc(sizeof(t_peticion_stdin));
    peticion->pid = pid;
    peticion->tamanio = tamanio;
    peticion->direccion_logica = direccion_logica;

    pthread_mutex_lock(&mutex_stdin);
    list_add(cola_espera_stdin, peticion);
    pthread_cond_signal(&cond_stdin);
    pthread_mutex_unlock(&mutex_stdin);

    return;
}

// IMPORTANTE: Debe ser llamada con mutex_lista_mutex bloqueado.
t_mutex* buscar_mutex(const char* nombre_mutex) {
    for (int i = 0; i < list_size(lista_mutex); i++) {
        t_mutex* m = list_get(lista_mutex, i);
        if (strcmp(m->nombre_mutex, nombre_mutex) == 0) {
            return m;
        }
    }
    return NULL;
}

void crear_mutex(char* nombre_mutex) {
    t_mutex* nuevo_mutex = malloc(sizeof(t_mutex));
    nuevo_mutex->nombre_mutex = strdup(nombre_mutex);
    nuevo_mutex->estado = 0; 
    nuevo_mutex->pid_proceso = -1;
    nuevo_mutex->cola_procesos = list_create();
    list_add(lista_mutex, nuevo_mutex);
    log_debug(log_ks, "Mutex '%s' creado.", nombre_mutex);
    return;
}

/**
 * actualizar_prioridad_proceso: Implementa la herencia de prioridad.
 * Si un proceso (`pid_duenio`) tiene menor prioridad que `prioridad_heredada`,
 * se le asigna temporalmente esta nueva prioridad. Si el proceso dueño estaba en
 * una cola de READY, se lo mueve a la cola de mayor prioridad que le corresponda.
 */
void actualizar_prioridad_proceso(pid_t pid_duenio, int prioridad_heredada) {
    t_proceso_pcb* proceso_duenio = NULL;
    int indice_cola_original = -1;
    bool encontrado_en_ready = false;
    pthread_mutex_t* mutex_estado_actual = NULL;

    // 1. Buscar en colas READY
    for (int i = 0; i < cantidad_niveles; i++) {
        pthread_mutex_lock(&array_colas_ready[i].mutex);
        proceso_duenio = buscar_proceso_por_id(pid_duenio, array_colas_ready[i].cola);
        if (proceso_duenio != NULL) {
            indice_cola_original = i;
            encontrado_en_ready = true;
            break; // Encontrado, mantener el lock para posible remoción
        }
        pthread_mutex_unlock(&array_colas_ready[i].mutex);
    }

    // 2. Si no está en READY, buscar en EXEC
    if (!encontrado_en_ready) {
        pthread_mutex_lock(&mutex_cola_exec);
        proceso_duenio = buscar_proceso_por_id(pid_duenio, cola_exec);
        if (proceso_duenio != NULL) {
            mutex_estado_actual = &mutex_cola_exec;
        } else {
            pthread_mutex_unlock(&mutex_cola_exec);
        }
    }

    // 3. El dueño también puede estar bloqueado (por ejemplo, ejecutando SLEEP).
    if (proceso_duenio == NULL) {
        pthread_mutex_lock(&mutex_cola_block);
        proceso_duenio = buscar_proceso_por_id(pid_duenio, cola_block);
        if (proceso_duenio != NULL) {
            mutex_estado_actual = &mutex_cola_block;
        } else {
            pthread_mutex_unlock(&mutex_cola_block);
        }
    }

    // 4. También puede haber sido suspendido mientras estaba bloqueado.
    if (proceso_duenio == NULL) {
        pthread_mutex_lock(&mutex_cola_susp_block);
        proceso_duenio = buscar_proceso_por_id(pid_duenio, cola_susp_block);
        if (proceso_duenio != NULL) {
            mutex_estado_actual = &mutex_cola_susp_block;
        } else {
            pthread_mutex_unlock(&mutex_cola_susp_block);
        }
    }

    // 5. O puede estar esperando en SUSP_READY.
    if (proceso_duenio == NULL) {
        pthread_mutex_lock(&mutex_cola_susp_ready);
        proceso_duenio = buscar_proceso_por_id(pid_duenio, cola_susp_ready);
        if (proceso_duenio != NULL) {
            mutex_estado_actual = &mutex_cola_susp_ready;
        } else {
            pthread_mutex_unlock(&mutex_cola_susp_ready);
        }
    }

    // 6. Si no se encontró o la prioridad a heredar no es mayor (menor valor), no hacer nada.
    if (proceso_duenio == NULL || prioridad_heredada >= proceso_duenio->prioridad) {
        if (encontrado_en_ready) {
            pthread_mutex_unlock(&array_colas_ready[indice_cola_original].mutex); // Liberar el lock que mantuvimos
        } else if (mutex_estado_actual != NULL) {
            pthread_mutex_unlock(mutex_estado_actual);
        }
        return;
    }

    // 7. Actualizar prioridad
    int prioridad_anterior = proceso_duenio->prioridad;
    proceso_duenio->prioridad = prioridad_heredada;
    log_info(log_ks, "## %d Cambio de prioridad: %d - %d", proceso_duenio->pid, prioridad_anterior, proceso_duenio->prioridad);

    // 8. Si estaba en READY, moverlo de cola (sin afectar el semáforo del planificador)
    if (encontrado_en_ready) {
        t_proceso_pcb* pcb_removido = remover_proceso_por_pid(array_colas_ready[indice_cola_original].cola, pid_duenio);
        pthread_mutex_unlock(&array_colas_ready[indice_cola_original].mutex);

        if (pcb_removido) {
            // Agregar a la nueva cola correspondiente
            int indice_cola_nueva = (algoritmo_global == CMN) ? pcb_removido->prioridad : 0;
            if (indice_cola_nueva < 0 || indice_cola_nueva >= cantidad_niveles) {
                indice_cola_nueva = 0; // Fallback
            }

            pthread_mutex_lock(&array_colas_ready[indice_cola_nueva].mutex);
            list_add(array_colas_ready[indice_cola_nueva].cola, pcb_removido);
            pthread_mutex_unlock(&array_colas_ready[indice_cola_nueva].mutex);

            log_debug(log_ks, "Proceso PID<%d> movido de cola READY %d a %d por herencia de prioridad.",
                      pcb_removido->pid, indice_cola_original, indice_cola_nueva);
        }
    } else if (mutex_estado_actual != NULL) {
        pthread_mutex_unlock(mutex_estado_actual);
    }
    // Si no estaba en READY, solo se actualizó la prioridad. Cuando vuelva a
    // READY, agregar_proceso_a_ready() lo ubicará en la cola correspondiente.
}
