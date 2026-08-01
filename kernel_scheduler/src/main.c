#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <semaphore.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/socket.h>
#include <time.h>
#include <commons/collections/queue.h>
#include <commons/collections/list.h>
#include <commons/config.h>
#include <commons/log.h>
#include <utils/connect.h>
#include <utils/hello.h>

#include "protocolo_cpu.h"
#include "protocolIO.h"

#define RUTA_CONFIG "scheduler.config"

// ==========================
// CONFIGURACION (leida de kernel.config)
// ==========================

typedef enum {
    ALGO_FIFO,
    ALGO_RR,
    ALGO_CMN
} t_algoritmo_global;

typedef enum {
    ALGO_COLA_FIFO,
    ALGO_COLA_RR
} t_algoritmo_cola;

t_algoritmo_global algoritmo_global = ALGO_FIFO;

int cantidad_colas = 1;                  // 1 para FIFO/RR, N para CMN
t_algoritmo_cola* algoritmo_por_cola;     // solo relevante en CMN
int rr_quantum_ms = 1000;
int desalojo_entre_colas = 0;             // QUEUE_PREEMPTION, solo aplica a CMN
int suspension_timeout_ms = 35000;        // leido y logueado; mediano plazo no implementado aca
t_log* logger;
// ==========================
// ESTADOS
// ==========================

typedef enum {
    NEW,
    READY,
    EXEC,
    BLOCK,
    READY_SUSPENDED,
    BLOCKED_SUSPENDED,
    EXIT_STATE
} t_estado;
char* nombre_estado(t_estado estado)
{
    switch(estado)
    {
        case NEW:
            return "NEW";

        case READY:
            return "READY";

        case EXEC:
            return "EXEC";

        case BLOCK:
            return "BLOCK";

        case READY_SUSPENDED:
            return "READY_SUSPENDED";

        case BLOCKED_SUSPENDED:
            return "BLOCKED_SUSPENDED";

        case EXIT_STATE:
            return "EXIT";

        default:
            return "DESCONOCIDO";
    }
}
// ==========================
// PCB
// ==========================
typedef struct {
    uint32_t pid;
    t_estado estado;
    int prioridad;     // 0 en FIFO/RR; [0, cantidad_colas-1] en CMN
    int prioridad_heredada;  // -1 si no heredó; >= 0 si heredó de otro proceso
    char path[256];
    int cpu_asignada;  // id de la CPU que lo esta ejecutando (valido solo en EXEC)
        uint32_t stdin_direccion_fisica;  
    uint32_t stdin_cantidad;
    uint32_t quantum_gen;
    time_t hora_suspension;          
} t_pcb;

t_pcb* buscar_en_block(uint32_t pid);
void pasar_a_ready(t_pcb* pcb);

// ==========================
// COLAS
// ==========================


 
t_queue* cola_new;
t_list* cola_ready_suspendido;
t_queue* cola_block_suspendido;
t_queue* cola_exit;
t_queue** colas_prioridad; // array de tamanio cantidad_colas

t_list* lista_blocked;
pthread_mutex_t mutex_blocked;

// ==========================
// MUTEXES
// ==========================
pthread_mutex_t mutex_new;
pthread_mutex_t mutex_ready;
pthread_mutex_t mutex_ready_suspendido;
pthread_mutex_t mutex_block_suspendido;
pthread_mutex_t mutex_exit;
pthread_mutex_t mutex_fd_memory;

// ==========================
// MUTEXES DEL SISTEMA
// ==========================
typedef struct {
    char     nombre[32];
    int      pid_duenio;    // -1 si libre
    t_list*  cola_espera;   // t_pcb* bloqueados esperando este mutex
} t_mutex_sistema;

t_list*         mutexes_sistema;
pthread_mutex_t mutex_mutexes_sistema;

typedef struct {
    uint32_t id_cpu;
    int fd_cpu;          // canal principal (envío de PID / t_cpu_return)
    int fd_interrupt;    // canal de interrupción de ESTA cpu
    t_pcb* exec_actual;  // qué PCB está corriendo en ESTA cpu (o NULL si libre)
    pthread_mutex_t mutex; // protege exec_actual y los sends por fd_cpu
} t_cpu_conectada;
t_list* cpus_conectadas;
pthread_mutex_t mutex_cpus_conectadas;
// ==========================
// SEMAFOROS
// ==========================
sem_t sem_new;
sem_t sem_ready;
sem_t sem_ready_suspendido;
sem_t sem_cpu_libre;

// ==========================
// SOCKETS
// ==========================
int fd_memory;
int fd_escucha_compactacion;
int fd_memory_compactacion = -1;
int fd_escucha_io;
int fd_escucha_cpu;
int fd_escucha_interrupt;

t_list* pids_desalojados_por_compactacion;
pthread_mutex_t mutex_pids_compactacion = PTHREAD_MUTEX_INITIALIZER;

int fd_io_stdin;
int fd_io_stdout;
int fd_io_sleep;

// La CPU conectada le informa su id por el canal de interrupcion; lo
// guardamos para loguear, pero como en este checkpoint manejamos una
// sola CPU conectada (fd_cpu unico, ver esperar_cpu()), alcanza con un
// solo fd de interrupcion tambien.



// ==========================
// LECTURA DE CONFIG
// ==========================
void* aceptar_cpus(void* arg);
void* aceptar_interrupciones(void* arg);
void manejar_bsod(void);
t_pcb* sacar_mejor_candidato_ready_suspendido(void);
t_algoritmo_global parsear_algoritmo_global(char* str) {
    if (strcmp(str, "FIFO") == 0) return ALGO_FIFO;
    if (strcmp(str, "RR") == 0) return ALGO_RR;
    if (strcmp(str, "CMN") == 0) return ALGO_CMN;

    log_warning(logger, "PLANIFICATION_ALGORITHM='%s' desconocido, se utilizará FIFO", str);
    return ALGO_FIFO;
}

// Parsea algo como "[FIFO,RR,RR,FIFO,RR,FIFO]" (formato de lista de
// commons/config) en un array de t_algoritmo_cola. Devuelve la cantidad
// de elementos encontrados.
int parsear_lista_algoritmos(char* raw, t_algoritmo_cola** out) {
    char* copia = strdup(raw);

    // Sacamos corchetes si vinieran incluidos en el string crudo.
    int len = strlen(copia);
    if (len > 0 && copia[0] == '[') memmove(copia, copia + 1, len);
    len = strlen(copia);
    if (len > 0 && copia[len - 1] == ']') copia[len - 1] = '\0';

    int capacidad = 16;
    t_algoritmo_cola* arr = malloc(sizeof(t_algoritmo_cola) * capacidad);
    int cantidad = 0;

    char* token = strtok(copia, ",");
    while (token != NULL) {
        if (cantidad >= capacidad) {
            capacidad *= 2;
            arr = realloc(arr, sizeof(t_algoritmo_cola) * capacidad);
        }

        // Saltar espacios eventuales
        while (*token == ' ') token++;

        if (strcmp(token, "FIFO") == 0) {
            arr[cantidad] = ALGO_COLA_FIFO;
        } else if (strcmp(token, "RR") == 0) {
            arr[cantidad] = ALGO_COLA_RR;
        } else {
            log_warning(logger, "Algoritmo de cola '%s' desconocido, se utilizará FIFO", token);
            arr[cantidad] = ALGO_COLA_FIFO;
        }

        cantidad++;
        token = strtok(NULL, ",");
    }

    free(copia);
    *out = arr;
    return cantidad;
}

void cargar_config(char* ruta) {
    t_config* config = config_create(ruta);

    if (config == NULL) {
        log_info(logger, "ADVERTENCIA: no se pudo abrir %s, uso valores por defecto (FIFO, 1 cola)\n", RUTA_CONFIG);
        algoritmo_global = ALGO_FIFO;
        cantidad_colas = 1;
        algoritmo_por_cola = malloc(sizeof(t_algoritmo_cola));
        algoritmo_por_cola[0] = ALGO_COLA_FIFO;
        rr_quantum_ms = 1000;
        desalojo_entre_colas = 0;
        suspension_timeout_ms = 35000;
        return;
    }

    if (config_has_property(config, "PLANIFICATION_ALGORITHM")) {
        algoritmo_global = parsear_algoritmo_global(
            config_get_string_value(config, "PLANIFICATION_ALGORITHM")
        );
    }

    if (config_has_property(config, "RR_QUANTUM")) {
        rr_quantum_ms = config_get_int_value(config, "RR_QUANTUM");
    }

    if (config_has_property(config, "QUEUE_PREEMPTION")) {
        char* val = config_get_string_value(config, "QUEUE_PREEMPTION");
        desalojo_entre_colas = (strcmp(val, "TRUE") == 0 || strcmp(val, "true") == 0);
    }

    if (config_has_property(config, "SUSPENSION_TIMEOUT")) {
        suspension_timeout_ms = config_get_int_value(config, "SUSPENSION_TIMEOUT");
    }

    if (algoritmo_global == ALGO_CMN && config_has_property(config, "QUEUES_ALGORITHMS")) {
        char* raw = config_get_string_value(config, "QUEUES_ALGORITHMS");
        cantidad_colas = parsear_lista_algoritmos(raw, &algoritmo_por_cola);

        if (cantidad_colas == 0) {
            log_info(logger, "ADVERTENCIA: QUEUES_ALGORITHMS vacio, uso 1 cola FIFO\n");
            cantidad_colas = 1;
            algoritmo_por_cola = malloc(sizeof(t_algoritmo_cola));
            algoritmo_por_cola[0] = ALGO_COLA_FIFO;
        }
    } else {
        // FIFO y RR globales usan una unica "cola" logica (prioridad 0).
        cantidad_colas = 1;
        algoritmo_por_cola = malloc(sizeof(t_algoritmo_cola));
        algoritmo_por_cola[0] = (algoritmo_global == ALGO_RR) ? ALGO_COLA_RR : ALGO_COLA_FIFO;
    }

    config_destroy(config);

    log_info(logger,
        "## Config cargada: algoritmo=%s, cantidad_colas=%d, quantum=%dms, desalojo=%s, suspension_timeout=%dms\n",
        algoritmo_global == ALGO_FIFO ? "FIFO" : (algoritmo_global == ALGO_RR ? "RR" : "CMN"),
        cantidad_colas,
        rr_quantum_ms,
        desalojo_entre_colas ? "TRUE" : "FALSE",
        suspension_timeout_ms
    );
}

// Dado el algoritmo de la cola de una prioridad puntual, indica si esa
// cola corta por quantum (RR) o no (FIFO).
int cola_es_rr(int prioridad) {
    if (prioridad < 0 || prioridad >= cantidad_colas) return 0;
    return algoritmo_por_cola[prioridad] == ALGO_COLA_RR;
}

// ==========================
// BUSCAR EN BLOCKED
// ==========================
t_pcb* buscar_en_block(uint32_t pid) {

    t_pcb* encontrado = NULL;

    pthread_mutex_lock(&mutex_blocked);

    int tamanio = list_size(lista_blocked);

    for (int i = 0; i < tamanio; i++) {

        t_pcb* pcb = list_get(lista_blocked, i);

        if (pcb->pid == pid) {
            encontrado = pcb;
            list_remove(lista_blocked, i);
            break;
        }
    }

    pthread_mutex_unlock(&mutex_blocked);

    return encontrado;
}

// ==========================
// INIT DE ESTRUCTURAS
// ==========================
void iniciar_colas() {
    cola_ready_suspendido = list_create();
    cola_new = queue_create();
    cola_exit = queue_create();
    cola_block_suspendido = queue_create();

    colas_prioridad = malloc(sizeof(t_queue*) * cantidad_colas);
    for (int i = 0; i < cantidad_colas; i++) {
        colas_prioridad[i] = queue_create();
    }
}

void iniciar_mutexes() {
    cpus_conectadas = list_create();
pthread_mutex_init(&mutex_cpus_conectadas, NULL);
    pthread_mutex_init(&mutex_new, NULL);
    pthread_mutex_init(&mutex_ready, NULL);
    pthread_mutex_init(&mutex_block_suspendido, NULL);
    pthread_mutex_init(&mutex_ready_suspendido, NULL);
    pthread_mutex_init(&mutex_exit, NULL);
    pthread_mutex_init(&mutex_fd_memory, NULL);
     lista_blocked = list_create();
    pthread_mutex_init(&mutex_blocked, NULL);

    mutexes_sistema = list_create();
    pthread_mutex_init(&mutex_mutexes_sistema, NULL);

    pids_desalojados_por_compactacion = list_create();
}

void destruir_sistema() {
    log_info(logger, "Cerrando Kernel Scheduler...\n");
    exit(0);
}

void iniciar_semaforos() {
    sem_init(&sem_new, 0, 0);
    sem_init(&sem_ready, 0, 0);
    sem_init(&sem_ready_suspendido, 0, 0);
    sem_init(&sem_cpu_libre, 0, 0);
}


// ==========================
// MOSTRAR COLAS
// ==========================
void mostrar_colas() {

    int new_size, ready_size, block_size, exit_size;

    pthread_mutex_lock(&mutex_new);
    new_size = queue_size(cola_new);
    pthread_mutex_unlock(&mutex_new);

    pthread_mutex_lock(&mutex_ready);
    ready_size = 0;
    for (int i = 0; i < cantidad_colas; i++) {
        ready_size += queue_size(colas_prioridad[i]);
    }
    pthread_mutex_unlock(&mutex_ready);

    pthread_mutex_lock(&mutex_blocked);
    block_size = list_size(lista_blocked);
    pthread_mutex_unlock(&mutex_blocked);

    pthread_mutex_lock(&mutex_exit);
    exit_size = queue_size(cola_exit);
    pthread_mutex_unlock(&mutex_exit);

    log_info(logger, "\n");
    log_info(logger, 
        "NEW: %d | READY: %d | BLOCK: %d | EXIT: %d\n",
        new_size, ready_size, block_size, exit_size
    );
    log_info(logger, "\n");
}

// ==========================
// CREACION DE PCB
// ==========================
t_pcb* crear_pcb(uint32_t pid, const char* path) {

    t_pcb* pcb = malloc(sizeof(t_pcb));

    pcb->pid = pid;
    pcb->estado = NEW;
    pcb->prioridad = 0;
    pcb->prioridad_heredada = -1;
    pcb->cpu_asignada = -1;
    pcb->quantum_gen = 0;
    strncpy(pcb->path, path, sizeof(pcb->path) - 1);
    pcb->path[sizeof(pcb->path) - 1] = '\0';

    log_info(logger, "## (%u) Se crea el proceso - Estado: NEW", pid);

    return pcb;
}

// Avisa a Kernel Memory que existe un proceso nuevo, para que cree su
// contexto y cargue el programa desde 'path'. Sin esto, la CPU jamas
// puede pedir contexto/fetch para este PID (Kernel Memory respondia
// "ctx == NULL" para todo).
//
// Protocolo (ver OP_CREAR_PROCESO en kernel_memory): se manda el pid y
// despues el path en un buffer fijo de 256 bytes (mismo tamanio que lee
// kernel_memory del otro lado).
int avisar_proceso_creado(uint32_t pid, const char* path)
{
    log_info(logger, "ENTRE A avisar_proceso_creado\n");

    int32_t operacion = OP_CREAR_PROCESO;

    char buffer_path[256];
    memset(buffer_path, 0, sizeof(buffer_path));
    strncpy(buffer_path, path, sizeof(buffer_path) - 1);

    pthread_mutex_lock(&mutex_fd_memory);

    send(fd_memory, &operacion, sizeof(int32_t), 0);
    send(fd_memory, &pid, sizeof(uint32_t), 0);
    send(fd_memory, buffer_path, sizeof(buffer_path), 0);

    log_info(logger, "TERMINE LOS SEND\n");

    int32_t estado;

    log_info(logger, "VOY A HACER RECV\n");

    recv(fd_memory, &estado, sizeof(int32_t), MSG_WAITALL);

    pthread_mutex_unlock(&mutex_fd_memory);

    log_info(logger, "RECIBI %d\n", estado);

    log_info(logger, "SCHEDULER: respuesta de Memory = %d\n", estado);


    log_info(logger, "## PID %u: aviso de creacion enviado a Kernel Memory\n", pid);

    if (estado != 0)
    {
        log_info(logger, "ERROR: Kernel Memory no pudo crear el proceso %u\n", pid);
        return -1;
    }

    return 0;
}

// ==========================
// INTERRUPCION (envio real al canal dedicado)
// ==========================

// Manda por el socket de interrupcion una orden de desalojo para 'pid'.
// Asume una unica CPU conectada (fd_interrupt_cpu), que es el escenario
// de este checkpoint; si mas adelante se soportan multiples CPUs, esto
// deberia recorrer una lista de fds de interrupcion y mandar solo al que
// corresponda segun pcb->cpu_asignada.
void enviar_interrupcion(uint32_t pid) {

    pthread_mutex_lock(&mutex_cpus_conectadas);

    for (int i = 0; i < list_size(cpus_conectadas); i++) {
        t_cpu_conectada* cpu = list_get(cpus_conectadas, i);

        pthread_mutex_lock(&cpu->mutex);

        if (cpu->exec_actual != NULL && cpu->exec_actual->pid == pid) {
            if (cpu->fd_interrupt == -1) {
                log_info(logger, "ADVERTENCIA: se quiso interrumpir PID %u pero la CPU %u no tiene canal de interrupcion activo\n", pid, cpu->id_cpu);
                pthread_mutex_unlock(&cpu->mutex);
                break;
            }

            t_interrupcion msg;
            msg.pid = pid;
            send(cpu->fd_interrupt, &msg, sizeof(t_interrupcion), 0);

            log_info(logger, "[INTERRUPT] Enviada orden de desalojo para PID %u (CPU %u)\n", pid, cpu->id_cpu);

            pthread_mutex_unlock(&cpu->mutex);
            break;
        }

        pthread_mutex_unlock(&cpu->mutex);
    }

    pthread_mutex_unlock(&mutex_cpus_conectadas);
}

// ==========================
// READY / EXPROPIACION
// ==========================

// Se libera mutex_exec ANTES de tocar colas_prioridad/sem_ready/sem_cpu_libre
// para no anidar locks innecesariamente ni arriesgar deadlock si en algun
// momento se agregan mas mutexes a la cadena. Ademas, la interrupcion real
// (enviar_interrupcion) reemplaza el viejo TODO: ahora el desalojo SI le
// llega a la CPU.

void verificar_desalojo(t_pcb* nuevo) {

    if (algoritmo_global != ALGO_CMN || !desalojo_entre_colas) {
        return; // expropiacion entre colas solo aplica a CMN con QUEUE_PREEMPTION=TRUE
    }

    t_pcb* desalojado = NULL;

    pthread_mutex_lock(&mutex_cpus_conectadas);

    for (int i = 0; i < list_size(cpus_conectadas); i++) {
        t_cpu_conectada* cpu = list_get(cpus_conectadas, i);

        pthread_mutex_lock(&cpu->mutex);

        if (cpu->exec_actual != NULL &&
            nuevo->prioridad < cpu->exec_actual->prioridad) {
    printf("desaloja correcamente");
            log_info(logger,
"## (%u) Prioridad: %d - Desalojado por cola más prioritaria por el proceso %u con prioridad %d",
cpu->exec_actual->pid,
cpu->exec_actual->prioridad,
nuevo->pid,
nuevo->prioridad);

            desalojado = cpu->exec_actual;
            pthread_mutex_unlock(&cpu->mutex);
            break; // alcanza con desalojar una CPU para hacerle lugar a 'nuevo'
        }else{
            printf("no esta cumpliendo la condicion");
        }

        pthread_mutex_unlock(&cpu->mutex);
    }

    pthread_mutex_unlock(&mutex_cpus_conectadas);

    if (desalojado != NULL) {
        // El reencolado de 'desalojado' en READY y la liberacion de
        // sem_cpu_libre NO se hacen aca: se hacen cuando la CPU confirma
        // el desalojo devolviendo el t_cpu_return con MOTIVO_INTERRUPTED
        // (ver escuchar_cpu). Hacerlo aca, antes de que la CPU realmente
        // corte, duplicaria el PCB: estaria en READY de nuevo mientras la
        // CPU todavia lo sigue ejecutando.
        enviar_interrupcion(desalojado->pid);
    }
}

void pasar_a_ready(t_pcb* pcb) {
    t_estado estado_anterior = pcb->estado;

    pcb->estado = READY;

    log_info(logger,
        "## (%u) Pasa del estado %s al estado READY",
        pcb->pid,
        nombre_estado(estado_anterior)
    );
    int prioridad = pcb->prioridad;
    if (prioridad < 0 || prioridad >= cantidad_colas) {
        log_error(logger,
            "## (%u) ADVERTENCIA: prioridad %d fuera de rango [0,%d), se usa cola 0 como fallback defensivo",
            pcb->pid, prioridad, cantidad_colas);
        prioridad = 0;
    }
    pthread_mutex_lock(&mutex_ready);
    queue_push(colas_prioridad[prioridad], pcb);
    pthread_mutex_unlock(&mutex_ready);


    sem_post(&sem_ready);
    verificar_desalojo(pcb);
}
void pasar_a_ready_al_frente(t_pcb* pcb) {
    t_estado estado_anterior = pcb->estado;
    pcb->estado = READY;

    log_info(logger,
        "## (%u) Pasa del estado %s al estado READY (al frente, por compactación)",
        pcb->pid, nombre_estado(estado_anterior));

    int prioridad = pcb->prioridad;
    if (prioridad < 0 || prioridad >= cantidad_colas) prioridad = 0;

    pthread_mutex_lock(&mutex_ready);

    t_list* temp = list_create();
    while (!queue_is_empty(colas_prioridad[prioridad])) {
        list_add(temp, queue_pop(colas_prioridad[prioridad]));
    }
    queue_push(colas_prioridad[prioridad], pcb);
    for (int i = 0; i < list_size(temp); i++) {
        queue_push(colas_prioridad[prioridad], list_get(temp, i));
    }
    list_destroy(temp);

    pthread_mutex_unlock(&mutex_ready);

    sem_post(&sem_ready);
}
void pasar_a_ready_suspendido(t_pcb* pcb)
{
    t_estado anterior = pcb->estado; 

    pcb->estado = READY_SUSPENDED;
    pcb->hora_suspension = time(NULL);   // NUEVO

    pthread_mutex_lock(&mutex_ready_suspendido);
    list_add(cola_ready_suspendido, pcb);   // antes: queue_push
    pthread_mutex_unlock(&mutex_ready_suspendido);

    sem_post(&sem_ready_suspendido);

   log_info(logger, "## (%u) Pasa del estado %s al estado READY_SUSPENDED", pcb->pid, nombre_estado(anterior));
}

void pasar_a_block_suspendido(t_pcb* pcb)
{
    t_estado anterior = pcb->estado; 
    pcb->estado = BLOCKED_SUSPENDED;

    pthread_mutex_lock(&mutex_block_suspendido);
    queue_push(cola_block_suspendido, pcb);
    pthread_mutex_unlock(&mutex_block_suspendido);

   log_info(logger, "## (%u) Pasa del estado %s al estado BLOCKED_SUSPENDED", pcb->pid, nombre_estado(anterior));
}

int avisar_finalizacion_proceso(uint32_t pid)
{
    int32_t op = OP_FINALIZAR_PROCESO;
    pthread_mutex_lock(&mutex_fd_memory);
    send(fd_memory, &op, sizeof(int32_t), 0);
    send(fd_memory, &pid, sizeof(uint32_t), 0);

    int32_t estado;
    recv(fd_memory, &estado, sizeof(int32_t), MSG_WAITALL);
    pthread_mutex_unlock(&mutex_fd_memory);
    log_info(logger, "Scheduler: proceso %u finalizado en Memory\n", pid);

    return estado;
}

// ==========================
// EXIT
// ==========================
void pasar_a_exit(t_pcb* pcb, const char* motivo) {
    log_info(logger,
"## (%u) finalizó su ejecución con motivo de %s",
pcb->pid, motivo);
    avisar_finalizacion_proceso(pcb->pid);

    t_estado anterior = pcb->estado;

pcb->estado = EXIT_STATE;

log_info(logger,
"## (%u) Pasa del estado %s al estado EXIT",
pcb->pid,
nombre_estado(anterior));

    pthread_mutex_lock(&mutex_exit);
    queue_push(cola_exit, pcb);
    pthread_mutex_unlock(&mutex_exit);

    log_info(logger, "PID %u -> EXIT\n", pcb->pid);

    mostrar_colas();
}

void sacar_de_block(t_pcb* pcb)
{
    pthread_mutex_lock(&mutex_blocked);

    list_remove_element(lista_blocked, pcb);

    pthread_mutex_unlock(&mutex_blocked);
}


// ==========================
// SACAR DE READY
// ==========================
// CMN: respeta prioridad (recorre colas de 0 a N-1).
// FIFO/RR: una sola cola (cantidad_colas == 1), se comporta igual.
t_pcb* sacar_de_ready() {

    pthread_mutex_lock(&mutex_ready);

    for (int i = 0; i < cantidad_colas; i++) {

        if (!queue_is_empty(colas_prioridad[i])) {

            t_pcb* pcb = queue_pop(colas_prioridad[i]);

            pthread_mutex_unlock(&mutex_ready);
            return pcb;
        }
    }

    pthread_mutex_unlock(&mutex_ready);
    return NULL;
}

// ==========================
// ENVIAR A CPU
// ==========================
t_cpu_conectada* buscar_cpu_libre() {
    pthread_mutex_lock(&mutex_cpus_conectadas);

    t_cpu_conectada* elegida = NULL;

    for (int i = 0; i < list_size(cpus_conectadas); i++) {
        t_cpu_conectada* cpu = list_get(cpus_conectadas, i);

        pthread_mutex_lock(&cpu->mutex);
        if (cpu->exec_actual == NULL) {
            elegida = cpu;
            pthread_mutex_unlock(&cpu->mutex);
            break;
        }
        pthread_mutex_unlock(&cpu->mutex);
    }

    pthread_mutex_unlock(&mutex_cpus_conectadas);
    return elegida;
}

void enviar_a_cpu(t_pcb* pcb) {

    t_estado anterior = pcb->estado;

    pcb->estado = EXEC;

    log_info(logger,
"## (%u) Pasa del estado %s al estado EXEC",
pcb->pid,
nombre_estado(anterior));

    t_cpu_conectada* cpu = buscar_cpu_libre();

    if (cpu == NULL) {
        // No debería pasar (sem_cpu_libre ya garantizó que hay una libre),
        // pero por las dudas no perdemos el PCB.
        log_info(logger, "ADVERTENCIA: no se encontro CPU libre para PID %u\n", pcb->pid);
        pasar_a_ready(pcb);
        sem_post(&sem_cpu_libre);
        return;
    }

    pcb->cpu_asignada = (int) cpu->id_cpu;

    pthread_mutex_lock(&cpu->mutex);
    cpu->exec_actual = pcb;
    pthread_mutex_unlock(&cpu->mutex);

    log_info(logger, "\n=============================\n");
    log_info(logger, "ENVIANDO A CPU %u\n", cpu->id_cpu);
    log_info(logger, "PID=%u\n", pcb->pid);
    log_info(logger, "PCB=%p\n", (void*)pcb);
    log_info(logger, "PRIORIDAD=%d\n", pcb->prioridad);
    log_info(logger, "=============================\n");
    pthread_mutex_lock(&cpu->mutex);
cpu->exec_actual = pcb;
pthread_mutex_unlock(&cpu->mutex);
    int r = send(cpu->fd_cpu, &pcb->pid, sizeof(uint32_t), 0);

    log_info(logger, "send() devolvio %d\n", r);
    fflush(stdout);
}

t_pcb* buscar_en_block_suspendido(uint32_t pid)
{
    pthread_mutex_lock(&mutex_block_suspendido);

    int n = queue_size(cola_block_suspendido);

    for(int i=0;i<n;i++)
    {
        t_pcb* pcb = queue_pop(cola_block_suspendido);

        if(pcb->pid == pid)
        {
            pthread_mutex_unlock(&mutex_block_suspendido);
            return pcb;
        }

        queue_push(cola_block_suspendido, pcb);
    }

    pthread_mutex_unlock(&mutex_block_suspendido);
    return NULL;
}

void suspender_en_memory(uint32_t pid)
{
    int32_t op = OP_SUSPENDER_PROCESO;
    pthread_mutex_lock(&mutex_fd_memory);
    send(fd_memory, &op,sizeof(int32_t), 0);
    send(fd_memory, &pid,sizeof(uint32_t), 0);

    int32_t ok;
    recv(fd_memory, &ok, sizeof(int32_t), MSG_WAITALL);
    pthread_mutex_unlock(&mutex_fd_memory);
}

int dessuspender_en_memory(uint32_t pid)
{
    int32_t op = OP_DESSUSPENDER_PROCESO;
    pthread_mutex_lock(&mutex_fd_memory);
    send(fd_memory,&op,sizeof(int32_t),0);
    send(fd_memory,&pid,sizeof(uint32_t),0);

    int32_t ok;
    recv(fd_memory,&ok,sizeof(int32_t),MSG_WAITALL);
    pthread_mutex_unlock(&mutex_fd_memory);
    return ok;
}

typedef struct{
    t_pcb* pcb;
} t_arg_suspension;

void* vigilar_suspension(void* arg)
{
    t_arg_suspension* a = arg;

    usleep(suspension_timeout_ms * 1000);

    pthread_mutex_lock(&mutex_blocked);

    if (a->pcb->estado != BLOCK) {
        pthread_mutex_unlock(&mutex_blocked);
        free(a);
        return NULL;
    }

    list_remove_element(lista_blocked, a->pcb);

    log_info(logger, "[SUSPENSION] Suspendiendo PID %u\n", a->pcb->pid);

    suspender_en_memory(a->pcb->pid);

    pasar_a_block_suspendido(a->pcb);   // encola en cola_block_suspendido

    pthread_mutex_unlock(&mutex_blocked);   // recién ahora liberamos mutex_blocked

    free(a);

    return NULL;
}

void pasar_a_block(t_pcb* pcb) {
t_estado anterior = pcb->estado;

pcb->estado = BLOCK;

log_info(logger,
"## (%u) Pasa del estado %s al estado BLOCK",
pcb->pid,
nombre_estado(anterior));
    pthread_mutex_lock(&mutex_blocked);
    list_add(lista_blocked, pcb);
    pthread_mutex_unlock(&mutex_blocked);

    log_info(logger, "PID %u -> BLOCK\n", pcb->pid);

    t_arg_suspension* arg = malloc(sizeof(t_arg_suspension));
    arg->pcb = pcb;

    pthread_t hilo;
    pthread_create(&hilo, NULL, vigilar_suspension, arg);
    pthread_detach(hilo);
}


// ==========================
// HILO: VENCIMIENTO DE QUANTUM (RR)
// ==========================
// Para colas RR (incluida la cola unica en modo RR global), este hilo
// se encarga de mandar la interrupcion de fin de quantum. No usamos un
// timer por instruccion en la CPU (eso requeriria que la CPU conozca el
// quantum y el algoritmo, acoplando responsabilidades); en cambio el
// Scheduler arranca un timer cada vez que despacha un proceso a una cola
// RR, y si el proceso sigue en EXEC cuando se cumple el quantum, lo
// interrumpe igual que en una expropiacion por prioridad.
typedef struct {
    uint32_t pid;
    uint32_t gen_esperada;
} t_arg_quantum;

void* vigilar_quantum(void* arg) {
    t_arg_quantum* a = (t_arg_quantum*) arg;
    uint32_t pid_vigilado = a->pid;
    uint32_t gen_esperada = a->gen_esperada;
    free(a);

    usleep(rr_quantum_ms * 1000);

     int sigue_siendo_valido = 0;

    pthread_mutex_lock(&mutex_cpus_conectadas);
    for (int i = 0; i < list_size(cpus_conectadas); i++) {
        t_cpu_conectada* cpu = list_get(cpus_conectadas, i);
        pthread_mutex_lock(&cpu->mutex);
        if (cpu->exec_actual != NULL
            && cpu->exec_actual->pid == pid_vigilado
            && cpu->exec_actual->quantum_gen == gen_esperada) {
            sigue_siendo_valido = 1;
            pthread_mutex_unlock(&cpu->mutex);
            break;
        }
        pthread_mutex_unlock(&cpu->mutex);
    }
    pthread_mutex_unlock(&mutex_cpus_conectadas);

    if (sigue_siendo_valido) {
        log_info(logger,
            "## (%u) - Desalojado por fin de quantum",
            pid_vigilado);
        enviar_interrupcion(pid_vigilado);
    }
    // Si no coincide la generación, este timer es "viejo" (corresponde
    // a una entrada a EXEC anterior de este mismo PID) y lo descartamos
    // sin loguear ni interrumpir nada.

    return NULL;
}

void lanzar_vigilante_quantum_si_corresponde(t_pcb* pcb) {

    int es_rr = (algoritmo_global == ALGO_RR) || (algoritmo_global == ALGO_CMN && cola_es_rr(pcb->prioridad));

    if (!es_rr) return;

      // pcb->quantum_gen es un campo del PCB (no de la CPU), asi que no
    // necesita el lock de mutex_cpus_conectadas: solo un hilo a la vez
    // llega a este punto para un mismo pcb (el que lo despacho a EXEC).
    pcb->quantum_gen++;          // nueva generación para esta entrada a EXEC
    uint32_t gen_actual = pcb->quantum_gen;

    t_arg_quantum* arg = malloc(sizeof(t_arg_quantum));
    arg->pid = pcb->pid;
    arg->gen_esperada = gen_actual;   // <-- NUEVO

    pthread_t hilo;
    pthread_create(&hilo, NULL, vigilar_quantum, arg);
    pthread_detach(hilo);
}

t_mutex_sistema* buscar_mutex(const char* nombre) {
    for (int i = 0; i < list_size(mutexes_sistema); i++) {
        t_mutex_sistema* m = list_get(mutexes_sistema, i);
        if (strcmp(m->nombre, nombre) == 0) return m;
    }
    return NULL;
}

t_pcb* buscar_pcb_por_pid(uint32_t pid) {
    // Busca en todas las CPUs conectadas
    pthread_mutex_lock(&mutex_cpus_conectadas);
    for (int i = 0; i < list_size(cpus_conectadas); i++) {
        t_cpu_conectada* cpu = list_get(cpus_conectadas, i);
        pthread_mutex_lock(&cpu->mutex);
        if (cpu->exec_actual != NULL && cpu->exec_actual->pid == pid) {
            t_pcb* r = cpu->exec_actual;
            pthread_mutex_unlock(&cpu->mutex);
            pthread_mutex_unlock(&mutex_cpus_conectadas);
            return r;
        }
        pthread_mutex_unlock(&cpu->mutex);
    }
    pthread_mutex_unlock(&mutex_cpus_conectadas);

    pthread_mutex_lock(&mutex_blocked);
    for (int i = 0; i < list_size(lista_blocked); i++) {
        t_pcb* p = list_get(lista_blocked, i);
        if (p->pid == pid) {
            pthread_mutex_unlock(&mutex_blocked);
            return p;
        }
    }
    pthread_mutex_unlock(&mutex_blocked);

    pthread_mutex_lock(&mutex_ready);
    t_pcb* encontrado_en_ready = NULL;
    for (int i = 0; i < cantidad_colas; i++) {
        t_list* temp = list_create();
        while (!queue_is_empty(colas_prioridad[i])) {
            t_pcb* actual = queue_pop(colas_prioridad[i]);
            list_add(temp, actual);
            if (encontrado_en_ready == NULL && actual->pid == pid) {
                encontrado_en_ready = actual;
            }
        }
        for (int j = 0; j < list_size(temp); j++) {
            queue_push(colas_prioridad[i], list_get(temp, j));
        }
        list_destroy(temp);
    }
    pthread_mutex_unlock(&mutex_ready);

    return encontrado_en_ready;
}

// Aplica herencia de prioridad: si el solicitante tiene mayor prioridad
// (número menor) que el dueño actual, el dueño hereda temporalmente.
void aplicar_herencia(t_mutex_sistema* m, t_pcb* solicitante) {
    t_pcb* duenio = buscar_pcb_por_pid((uint32_t) m->pid_duenio);
    if (duenio == NULL) return;
    int anterior = duenio->prioridad;
    if (solicitante->prioridad < duenio->prioridad) {
        if (duenio->prioridad_heredada == -1) {
            duenio->prioridad_heredada = duenio->prioridad; // guardar original
        }
        duenio->prioridad = solicitante->prioridad;

        log_info(logger,
"## %u Cambio de prioridad: %d - %d",
duenio->pid,
anterior,
duenio->prioridad);    }
}

// Restaura la prioridad original del dueño tras liberar el mutex.
void restaurar_prioridad(t_pcb* pcb) {
    if (pcb->prioridad_heredada != -1) {
        log_info(logger,"## %u Cambio de prioridad: %d - %d",
        pcb->pid, pcb->prioridad, pcb->prioridad_heredada);
        pcb->prioridad = pcb->prioridad_heredada;
        pcb->prioridad_heredada = -1;
    }
}

void escribir_stdin_en_memoria(uint32_t pid, uint32_t direccion, uint32_t tamanio, void* buffer)
{
    int32_t op = OP_ESCRIBIR_MEMORIA;

    pthread_mutex_lock(&mutex_fd_memory);

    send(fd_memory, &op, sizeof(int32_t), 0);
    send(fd_memory, &pid, sizeof(uint32_t), 0);
    send(fd_memory, &direccion, sizeof(uint32_t), 0);
    send(fd_memory, &tamanio, sizeof(uint32_t), 0);
    send(fd_memory, buffer, tamanio, 0);

    int32_t estado;
    recv(fd_memory, &estado, sizeof(int32_t), MSG_WAITALL);

    pthread_mutex_unlock(&mutex_fd_memory);

    if (estado != 0) {
        log_info(logger, "## Error escribiendo STDIN de PID %u en memoria\n", pid);
    }
}


// ==========================
// ESCUCHAR CPU (protocolo unificado t_cpu_return)
// ==========================
void* escuchar_cpu(void* arg) {

    t_cpu_conectada* cpu = (t_cpu_conectada*) arg;

    while (1) {

        log_info(logger, "ESCUCHAR_CPU %u: esperando retorno...\n", cpu->id_cpu);
        fflush(stdout);
        t_cpu_return ret;
        pthread_mutex_lock(&cpu->mutex);
cpu->exec_actual = NULL;
pthread_mutex_unlock(&cpu->mutex);
        if (recv(cpu->fd_cpu, &ret, sizeof(t_cpu_return), MSG_WAITALL) <= 0) {
            log_info(logger, "ERROR: se perdio la conexion con la CPU %u. Hilo escuchar_cpu finalizando.\n", cpu->id_cpu);

            // Sacar la CPU de la lista de conectadas
            pthread_mutex_lock(&mutex_cpus_conectadas);
            list_remove_element(cpus_conectadas, cpu);
            pthread_mutex_unlock(&mutex_cpus_conectadas);

            // Si tenia un proceso ejecutando, se re-encola a READY
            // (revisar enunciado de la catedra si en cambio corresponde EXIT)
            pthread_mutex_lock(&cpu->mutex);
            t_pcb* huerfano = cpu->exec_actual;
            cpu->exec_actual = NULL;
            pthread_mutex_unlock(&cpu->mutex);

            if (huerfano != NULL) {
                log_info(logger, "ADVERTENCIA: PID %u quedo huerfano por caida de CPU %u, se reencola a READY\n",
                    huerfano->pid, cpu->id_cpu);
                pasar_a_ready(huerfano);
            }

            if (cpu->fd_cpu != -1) close(cpu->fd_cpu);
            if (cpu->fd_interrupt != -1) close(cpu->fd_interrupt);
            pthread_mutex_destroy(&cpu->mutex);
            free(cpu);
            break;
        }

        log_info(logger, "ESCUCHAR_CPU %u: retorno pid=%u motivo=%u\n", cpu->id_cpu, ret.pid, ret.motivo);
        fflush(stdout);

        t_pcb* pcb = NULL;

        pthread_mutex_lock(&cpu->mutex);
        if (cpu->exec_actual != NULL && cpu->exec_actual->pid == ret.pid) {
            pcb = cpu->exec_actual;
            cpu->exec_actual = NULL;
        }
        pthread_mutex_unlock(&cpu->mutex);

        if (pcb == NULL) {
            log_info(logger, "ADVERTENCIA: la CPU %u devolvio PID %u pero no coincide con su exec_actual\n", cpu->id_cpu, ret.pid);
            sem_post(&sem_cpu_libre);
            continue;
        }

        switch ((t_motivo_retorno) ret.motivo) {

            case MOTIVO_EXIT:
                log_info(logger, "## (%u) - Solicitó syscall: EXIT", pcb->pid);
                pasar_a_exit(pcb, "EXIT");
                sem_post(&sem_cpu_libre);
                break;

            case MOTIVO_SEG_FAULT:
                pasar_a_exit(pcb, "SEGMENTATION_FAULT");
                sem_post(&sem_cpu_libre);
                break;

            case MOTIVO_ERROR_CONTEXTO:
                pasar_a_exit(pcb, "ERROR_CONTEXTO");
                sem_post(&sem_cpu_libre);
                break;

            case MOTIVO_ERROR_FETCH:
                pasar_a_exit(pcb, "ERROR_FETCH");
                sem_post(&sem_cpu_libre);
                break;

            case MOTIVO_BLOCK_IO: {
                t_solicitud_io solicitud;
                recv(cpu->fd_cpu, &solicitud, sizeof(t_solicitud_io), MSG_WAITALL);
                    const char* nombre_syscall_io =
                  (solicitud.tipo == IO_TIPO_STDIN)  ? "STDIN"  :
                     (solicitud.tipo == IO_TIPO_SLEEP)  ? "SLEEP"  :
                                              "STDOUT";
                    log_info(logger, "## (%u) - Solicitó syscall: %s", pcb->pid, nombre_syscall_io);
                    
                char* buffer_stdout = NULL;
                if (solicitud.tipo == IO_TIPO_STDOUT && solicitud.tamanio_datos > 0) {
                    buffer_stdout = malloc(solicitud.tamanio_datos);
                    recv(cpu->fd_cpu, buffer_stdout, solicitud.tamanio_datos, MSG_WAITALL);
                }

                pasar_a_block(pcb);

                int pid_wire = (int) pcb->pid;

                switch ((t_io_tipo) solicitud.tipo) {
                    case IO_TIPO_STDIN: {
                        op_code codigo = IO_STDIN_OP;
                        int cantidad_wire = (int) solicitud.parametro_numerico;
                        pcb->stdin_direccion_fisica = solicitud.direccion_fisica;
                        pcb->stdin_cantidad = solicitud.parametro_numerico;
                        send(fd_io_stdin, &codigo, sizeof(op_code), 0);
                        send(fd_io_stdin, &pid_wire, sizeof(int), 0);
                        send(fd_io_stdin, &cantidad_wire, sizeof(int), 0);
                        break;
                    }

                    case IO_TIPO_SLEEP: {
                        op_code codigo = IO_SLEEP_OP;
                        int ms_wire = (int) solicitud.parametro_numerico;

                        send(fd_io_sleep, &codigo, sizeof(op_code), 0);
                        send(fd_io_sleep, &pid_wire, sizeof(int), 0);
                        send(fd_io_sleep, &ms_wire, sizeof(int), 0);
                        break;
                    }

                    case IO_TIPO_STDOUT:
                    default: {
                        op_code codigo = IO_STDOUT_OP;
                        int size_wire = (int) solicitud.tamanio_datos;

                        send(fd_io_stdout, &codigo, sizeof(op_code), 0);
                        send(fd_io_stdout, &pid_wire, sizeof(int), 0);
                        send(fd_io_stdout, &size_wire, sizeof(int), 0);

                        if (buffer_stdout != NULL) {
                            send(fd_io_stdout, buffer_stdout, solicitud.tamanio_datos, 0);
                        }
                        break;
                    }
                }

                if (buffer_stdout != NULL) free(buffer_stdout);

                log_info(logger, "PID %u enviado a modulo IO (tipo=%u)\n", pcb->pid, solicitud.tipo);

                sem_post(&sem_cpu_libre);
                break;
            }

            case MOTIVO_MEM_ALLOC:
                 log_info(logger, "## (%u) - Solicitó syscall: MEM_ALLOC", pcb->pid);
    pasar_a_ready(pcb);
    sem_post(&sem_cpu_libre);
    break;

            case MOTIVO_MEM_FREE:
            log_info(logger, "## (%u) - Solicitó syscall: MEM_FREE", pcb->pid);
                pasar_a_ready(pcb);
                sem_post(&sem_cpu_libre);
                break;

            case MOTIVO_INTERRUPTED: {
                int por_compactacion = 0;

                pthread_mutex_lock(&mutex_pids_compactacion);
                for (int i = 0; i < list_size(pids_desalojados_por_compactacion); i++) {
                    uint32_t* p = list_get(pids_desalojados_por_compactacion, i);
                    if (*p == pcb->pid) {
                        por_compactacion = 1;
                        free(list_remove(pids_desalojados_por_compactacion, i));
                        break;
                    }
                }
                pthread_mutex_unlock(&mutex_pids_compactacion);

                if (por_compactacion) {
                    pasar_a_ready_al_frente(pcb);
                } else {
                    pasar_a_ready(pcb);
                }
                sem_post(&sem_cpu_libre);
                break;
            }

            case MOTIVO_MUTEX_CREATE: {
                t_solicitud_mutex sol;
                recv(cpu->fd_cpu, &sol, sizeof(t_solicitud_mutex), MSG_WAITALL);
                log_info(logger,
                "## (%u) - Solicitó syscall: MUTEX_CREATE",
                    pcb->pid);
                pthread_mutex_lock(&mutex_mutexes_sistema);

                t_mutex_sistema* m = buscar_mutex(sol.nombre);
                if (m == NULL) {
                    m = malloc(sizeof(t_mutex_sistema));
                    strncpy(m->nombre, sol.nombre, sizeof(m->nombre) - 1);
                    m->pid_duenio = -1;
                    m->cola_espera = list_create();
                    list_add(mutexes_sistema, m);
                    log_info(logger, "[MUTEX] Creado mutex '%s'\n", sol.nombre);
                } else {
                    log_info(logger, "[MUTEX] Mutex '%s' ya existe, ignorando\n",
                           sol.nombre);
                }

                pthread_mutex_unlock(&mutex_mutexes_sistema);

                int32_t ok = 0;
                send(cpu->fd_cpu, &ok, sizeof(int32_t), 0);
                send(cpu->fd_cpu, &pcb->pid, sizeof(uint32_t), 0);

                pthread_mutex_lock(&cpu->mutex);
                cpu->exec_actual = pcb;
                pthread_mutex_unlock(&cpu->mutex);
                break;
            }

            case MOTIVO_MUTEX_LOCK: {
                t_solicitud_mutex sol;
                recv(cpu->fd_cpu, &sol, sizeof(t_solicitud_mutex), MSG_WAITALL);
                log_info(logger,
"## (%u) - Solicitó syscall: MUTEX_LOCK",
pcb->pid);
                pthread_mutex_lock(&mutex_mutexes_sistema);
                t_mutex_sistema* m = buscar_mutex(sol.nombre);
                pthread_mutex_unlock(&mutex_mutexes_sistema);

                if (m == NULL) {
                    log_info(logger, "[MUTEX] ERROR: LOCK sobre mutex inexistente '%s'\n",
                           sol.nombre);
                    int32_t bloqueado = 0;
                    send(cpu->fd_cpu, &bloqueado, sizeof(int32_t), 0);
                    send(cpu->fd_cpu, &pcb->pid, sizeof(uint32_t), 0);
                    pthread_mutex_lock(&cpu->mutex);
                    cpu->exec_actual = pcb;
                    pthread_mutex_unlock(&cpu->mutex);
                    break;
                }

                pthread_mutex_lock(&mutex_mutexes_sistema);

                if (m->pid_duenio == -1) {
                    m->pid_duenio = (int) pcb->pid;
                    pthread_mutex_unlock(&mutex_mutexes_sistema);

                    log_info(logger,"[MUTEX] PID %u tomo '%s'\n", pcb->pid, sol.nombre);
                    log_info(logger,
"## (%u) Toma el Mutex %s",
pcb->pid,
sol.nombre);
                    int32_t bloqueado = 0;
                    send(cpu->fd_cpu, &bloqueado, sizeof(int32_t), 0);
                    send(cpu->fd_cpu, &pcb->pid, sizeof(uint32_t), 0);

                    pthread_mutex_lock(&cpu->mutex);
                    cpu->exec_actual = pcb;
                    pthread_mutex_unlock(&cpu->mutex);
                } else {
                    list_add(m->cola_espera, pcb);
                    aplicar_herencia(m, pcb);
                    pthread_mutex_unlock(&mutex_mutexes_sistema);

                    log_info(logger, "[MUTEX] PID %u bloqueado esperando '%s' (dueño: PID %d)\n",
                           pcb->pid, sol.nombre, m->pid_duenio);

                    pasar_a_block(pcb);

                    int32_t bloqueado = 1;
                    send(cpu->fd_cpu, &bloqueado, sizeof(int32_t), 0);

                    sem_wait(&sem_ready);
                    t_pcb* siguiente = sacar_de_ready();

                    if (siguiente != NULL) {
                        siguiente->estado = EXEC;
                        siguiente->cpu_asignada = (int) cpu->id_cpu;

                        pthread_mutex_lock(&cpu->mutex);
                        cpu->exec_actual = siguiente;
                        pthread_mutex_unlock(&cpu->mutex);

                        send(cpu->fd_cpu, &siguiente->pid, sizeof(uint32_t), 0);
                        lanzar_vigilante_quantum_si_corresponde(siguiente);
                    } else {
                        pthread_mutex_lock(&cpu->mutex);
                        cpu->exec_actual = pcb;
                        pthread_mutex_unlock(&cpu->mutex);
                        send(cpu->fd_cpu, &pcb->pid, sizeof(uint32_t), 0);
                    }
                }
                break;
            }

            case MOTIVO_MUTEX_UNLOCK: {
                t_solicitud_mutex sol;
                recv(cpu->fd_cpu, &sol, sizeof(t_solicitud_mutex), MSG_WAITALL);
                    log_info(logger,
"## (%u) - Solicitó syscall: MUTEX_UNLOCK",
pcb->pid);
                pthread_mutex_lock(&mutex_mutexes_sistema);
                t_mutex_sistema* m = buscar_mutex(sol.nombre);

                if (m == NULL || m->pid_duenio != (int) pcb->pid) {
                    pthread_mutex_unlock(&mutex_mutexes_sistema);
                    log_info(logger, "[MUTEX] ERROR: UNLOCK invalido sobre '%s' por PID %u\n",
                           sol.nombre, pcb->pid);
                    int32_t ok = 0;
                    send(cpu->fd_cpu, &ok, sizeof(int32_t), 0);
                    send(cpu->fd_cpu, &pcb->pid, sizeof(uint32_t), 0);
                    pthread_mutex_lock(&cpu->mutex);
                    cpu->exec_actual = pcb;
                    pthread_mutex_unlock(&cpu->mutex);
                    break;
                }

                restaurar_prioridad(pcb);

                if (list_size(m->cola_espera) > 0) {
                    t_pcb* siguiente_duenio = list_remove(m->cola_espera, 0);
                    m->pid_duenio = (int) siguiente_duenio->pid;
                    pthread_mutex_unlock(&mutex_mutexes_sistema);

                    log_info(logger, "## (%u) Libera el Mutex %s", pcb->pid, sol.nombre);
                    log_info(logger, "[MUTEX] PID %u libero '%s', lo toma PID %u\n",
                           pcb->pid, sol.nombre, siguiente_duenio->pid);

                    sacar_de_block(siguiente_duenio);
                    pasar_a_ready(siguiente_duenio);
                } else {
                    m->pid_duenio = -1;
                    pthread_mutex_unlock(&mutex_mutexes_sistema);

                    log_info(logger,
"## (%u) Libera el Mutex %s",
pcb->pid,
sol.nombre);
                }

                int32_t ok = 0;
                send(cpu->fd_cpu, &ok, sizeof(int32_t), 0);
                send(cpu->fd_cpu, &pcb->pid, sizeof(uint32_t), 0);

                pthread_mutex_lock(&cpu->mutex);
                cpu->exec_actual = pcb;
                pthread_mutex_unlock(&cpu->mutex);
                break;
            }

            case MOTIVO_INIT_PROC: {
                t_solicitud_init_proc sol;
                recv(cpu->fd_cpu, &sol, sizeof(t_solicitud_init_proc), MSG_WAITALL);
                
                log_info(logger, "## (%u) - Solicitó syscall: INIT_PROC", pcb->pid);
                log_info(logger, "[INIT_PROC] PID %u crea proceso '%s' con prioridad %d",
                         pcb->pid, sol.path, sol.prioridad);

                // La validacion de rango solo tiene sentido en CMN, donde
                // la prioridad determina en que cola se planifica. En
                // FIFO/RR hay una unica cola logica (cantidad_colas == 1)
                // y la prioridad del INIT_PROC no es significativa: se
                // acepta el proceso igual y se planifica en la cola 0.
                if (algoritmo_global == ALGO_CMN &&
                    (sol.prioridad < 0 || sol.prioridad >= cantidad_colas)) {
                    log_error(logger,
                        "[INIT_PROC] Prioridad %d fuera de rango [0,%d) - proceso '%s' NO planificado",
                        sol.prioridad, cantidad_colas, sol.path);

                    pthread_mutex_lock(&cpu->mutex);
                    cpu->exec_actual = pcb;
                    pthread_mutex_unlock(&cpu->mutex);

                    int32_t ok = 0;
                    send(cpu->fd_cpu, &ok, sizeof(int32_t), 0);
                    send(cpu->fd_cpu, &pcb->pid, sizeof(uint32_t), 0);
                    break;
                }

                static uint32_t proximo_pid_global = 100;
                uint32_t nuevo_pid = proximo_pid_global++;

                t_pcb* hijo = crear_pcb(nuevo_pid, sol.path);
                hijo->prioridad = (algoritmo_global == ALGO_CMN) ? sol.prioridad : 0;

                pthread_mutex_lock(&mutex_new);
                queue_push(cola_new, hijo);
                pthread_mutex_unlock(&mutex_new);

                sem_post(&sem_new);

                pthread_mutex_lock(&cpu->mutex);
                cpu->exec_actual = pcb;
                pthread_mutex_unlock(&cpu->mutex);

                int32_t ok = 0;
                send(cpu->fd_cpu, &ok, sizeof(int32_t), 0);
                send(cpu->fd_cpu, &pcb->pid, sizeof(uint32_t), 0);

                break;
            }

            default:
                log_info(logger, "ADVERTENCIA: motivo de retorno desconocido (%u) para PID %u\n", ret.motivo, ret.pid);
                pasar_a_exit(pcb, "DESCONOCIDO");
                sem_post(&sem_cpu_libre);
                break;
        }
    }

    return NULL;
}

// ==========================
// ESCUCHAR IO (los 3 sockets, no solo stdout)
// ==========================
// Cada modulo IO, al terminar su tarea, manda 2 enteros: pid y un flag de
// "ok" (ver atender_stdin/atender_stdout/atender_sleep). Antes solo se
// escuchaba fd_io_stdout, asi que un proceso bloqueado por STDIN o SLEEP
// jamas volvia a READY. Ahora hay un hilo por cada fd de IO.
typedef struct {
    int fd;
    const char* nombre;
} t_arg_escuchar_io;
void* escuchar_io_individual(void* arg) {
    t_arg_escuchar_io* a = (t_arg_escuchar_io*) arg;
    int fd = a->fd;
    const char* nombre = a->nombre;
    int es_stdin = (strcmp(nombre, "STDIN") == 0);

    while (1) {

        int pid;
        int ok;

        if (recv(fd, &pid, sizeof(int), MSG_WAITALL) <= 0) {
            log_info(logger, "Modulo IO (%s) desconectado\n", nombre);
            break;
        }

        if (recv(fd, &ok, sizeof(int), MSG_WAITALL) <= 0) {
            log_info(logger, "Modulo IO (%s) desconectado a mitad de mensaje\n", nombre);
            break;
        }

        

        t_pcb* pcb = buscar_en_block((uint32_t) pid);
        int estaba_suspendido = 0;

        if (pcb == NULL) {
            pcb = buscar_en_block_suspendido(pid);
            estaba_suspendido = 1;
        }

        if (pcb == NULL) {
            continue; // no debería pasar; nada que hacer si no lo encontramos
        }

        if (es_stdin) {
            char* buffer = malloc(pcb->stdin_cantidad);
            recv(fd, buffer, pcb->stdin_cantidad, MSG_WAITALL);
            escribir_stdin_en_memoria(pid, pcb->stdin_direccion_fisica, pcb->stdin_cantidad, buffer);
            free(buffer);
        }

        log_info(logger, "## (%d) finalizó IO y pasa a %s", pid, estaba_suspendido ? "SUSP. READY" : "READY");

        if (estaba_suspendido)
        
            pasar_a_ready_suspendido(pcb);
        else
            pasar_a_ready(pcb);
    }

    free(arg);
    return NULL;
}

void lanzar_hilos_io(void) {

    t_arg_escuchar_io* a_stdin = malloc(sizeof(t_arg_escuchar_io));
    a_stdin->fd = fd_io_stdin;
    a_stdin->nombre = "STDIN";

    t_arg_escuchar_io* a_stdout = malloc(sizeof(t_arg_escuchar_io));
    a_stdout->fd = fd_io_stdout;
    a_stdout->nombre = "STDOUT";

    t_arg_escuchar_io* a_sleep = malloc(sizeof(t_arg_escuchar_io));
    a_sleep->fd = fd_io_sleep;
    a_sleep->nombre = "SLEEP";

    pthread_t h1, h2, h3;
    pthread_create(&h1, NULL, escuchar_io_individual, a_stdin);
    pthread_create(&h2, NULL, escuchar_io_individual, a_stdout);
    pthread_create(&h3, NULL, escuchar_io_individual, a_sleep);

    pthread_detach(h1);
    pthread_detach(h2);
    pthread_detach(h3);
}

// ==========================
// ESPERAR CONEXIONES DE IO
// ==========================
void esperar_io() {

    int32_t handshake;
    int32_t ok = 0;

    log_info(logger, "Esperando IO STDIN...\n");
    fd_io_stdin = accept(fd_escucha_io, NULL, NULL);
    log_info(logger, "STDIN conectado\n");
    recv(fd_io_stdin, &handshake, sizeof(int32_t), MSG_WAITALL);
    send(fd_io_stdin, &ok, sizeof(int32_t), 0);

    log_info(logger, "Esperando IO STDOUT...\n");
    fd_io_stdout = accept(fd_escucha_io, NULL, NULL);
    log_info(logger, "STDOUT conectado\n");
    recv(fd_io_stdout, &handshake, sizeof(int32_t), MSG_WAITALL);
    send(fd_io_stdout, &ok, sizeof(int32_t), 0);

    log_info(logger, "Esperando IO SLEEP...\n");
    fd_io_sleep = accept(fd_escucha_io, NULL, NULL);
    log_info(logger, "SLEEP conectado\n");
    recv(fd_io_sleep, &handshake, sizeof(int32_t), MSG_WAITALL);
    send(fd_io_sleep, &ok, sizeof(int32_t), 0);

    log_info(logger, "Todos los IO conectados\n");

    lanzar_hilos_io();
}


// ==========================
// LARGO PLAZO
// ==========================
void* planificador_largo(void* arg) {

    while (1) {

        sem_wait(&sem_new);

        pthread_mutex_lock(&mutex_new);
        t_pcb* pcb = queue_pop(cola_new);
        pthread_mutex_unlock(&mutex_new);

        if (pcb != NULL) {

            log_info(logger, "[LARGO PLAZO] PID %u: NEW -> READY\n", pcb->pid);

            // Avisamos a Kernel Memory ANTES de pasarlo a READY: si la CPU
            // llega a pedir contexto/fetch antes de que el proceso exista
            // en Kernel Memory, va a fallar.
            avisar_proceso_creado(pcb->pid, pcb->path);

            pasar_a_ready(pcb);
        }
    }

    return NULL;
}

// ==========================
// CORTO PLAZO
// ==========================
void* planificador_corto(void* arg) {

    while (1) {

        log_info(logger, "PLANIFICADOR_CORTO: esperando...\n");
        fflush(stdout);

        sem_wait(&sem_ready);
        sem_wait(&sem_cpu_libre);

        log_info(logger, "PLANIFICADOR_CORTO: despertó\n");
        fflush(stdout);

        t_pcb* pcb = sacar_de_ready();

        if (pcb != NULL) {

            enviar_a_cpu(pcb);
            lanzar_vigilante_quantum_si_corresponde(pcb);

        } else {
            // Drift entre sem_ready y las colas reales: liberamos el
            // token de CPU libre para no quedar bloqueados de mas.
            sem_post(&sem_cpu_libre);
        }
    }

    return NULL;
}

// ==========================
// MEDIANO PLAZO
// ==========================

void* planificador_mediano(void* arg)
{
    while (1)
    {
        sem_wait(&sem_ready_suspendido);

        while (1)
        {
            t_pcb* pcb = sacar_mejor_candidato_ready_suspendido();
            if (pcb == NULL) break;   // no quedan suspendidos

            int resultado = dessuspender_en_memory(pcb->pid);

            if (resultado == 0) {
                pasar_a_ready(pcb);
                continue;   // probamos si entra otro más
            }

            log_warning(logger,
                "## (%u) No se pudo desuspender, permanece SUSPENDIDO",
                pcb->pid);

            pcb->estado = READY_SUSPENDED;
            pthread_mutex_lock(&mutex_ready_suspendido);
            list_add(cola_ready_suspendido, pcb);
            pthread_mutex_unlock(&mutex_ready_suspendido);

            break;   // el que sigue en prioridad/antigüedad probablemente tampoco entra
        }
    }

    return NULL;
}
/*
void* escuchar_memory(void* arg) {
    int32_t evento;

    while (1) {
        if (recv(fd_memory, &evento, sizeof(int32_t), MSG_WAITALL) <= 0) {
            log_info(logger, "Kernel Memory desconectado\n");
            break;
        }

        if (evento == OP_INICIO_COMPACTACION) {
            log_info(logger, "## Inicio de compactación");

            // Desalojar todas las CPUs enviando interrupción
            pthread_mutex_lock(&mutex_exec);
            if (exec_actual != NULL) {
                enviar_interrupcion(exec_actual->pid);
            }
            pthread_mutex_unlock(&mutex_exec);

            // Esperar a que la CPU confirme el desalojo
            // (escuchar_cpu lo maneja con MOTIVO_INTERRUPTED)
            // Usamos un semáforo para saber cuándo está libre
            sem_wait(&sem_cpu_libre);

            // Confirmar a Memory que puede compactar
            int32_t ok = 0;
            send(fd_memory, &ok, sizeof(int32_t), 0);

            // Esperar que Memory avise que terminó
            int32_t fin;
            recv(fd_memory, &fin, sizeof(int32_t), MSG_WAITALL);

            if (fin == OP_FIN_COMPACTACION) {
                log_info(logger, "## Fin de compactación");
            }

            // Devolver el token de CPU libre para que el planificador
            // corto pueda reanudar la ejecución
            sem_post(&sem_cpu_libre);
        }
    }

    return NULL;
}*/
void finalizar_pcb_por_bsod(t_pcb* pcb) {
    if (pcb == NULL) return;
    log_info(logger,
        "## (%u) finalizó su ejecución con motivo de %s",
        pcb->pid, "BSOD");
    free(pcb);
}

void manejar_bsod(void) {

    log_error(logger, "## Blue Screen of Death - Memoria corrupta, finalizando todos los Procesos");

     // EXEC (todas las CPUs conectadas)
    pthread_mutex_lock(&mutex_cpus_conectadas);
    for (int i = 0; i < list_size(cpus_conectadas); i++) {
        t_cpu_conectada* cpu = list_get(cpus_conectadas, i);
        pthread_mutex_lock(&cpu->mutex);
        if (cpu->exec_actual != NULL) {
            finalizar_pcb_por_bsod(cpu->exec_actual);
            cpu->exec_actual = NULL;
        }
        pthread_mutex_unlock(&cpu->mutex);
    }
    pthread_mutex_unlock(&mutex_cpus_conectadas);

    // NEW
    pthread_mutex_lock(&mutex_new);
    while (!queue_is_empty(cola_new)) {
        finalizar_pcb_por_bsod(queue_pop(cola_new));
    }
    pthread_mutex_unlock(&mutex_new);

    // READY (todas las colas de prioridad)
    pthread_mutex_lock(&mutex_ready);
    for (int i = 0; i < cantidad_colas; i++) {
        while (!queue_is_empty(colas_prioridad[i])) {
            finalizar_pcb_por_bsod(queue_pop(colas_prioridad[i]));
        }
    }
    pthread_mutex_unlock(&mutex_ready);

    // BLOCK
    pthread_mutex_lock(&mutex_blocked);
    while (list_size(lista_blocked) > 0) {
        finalizar_pcb_por_bsod(list_remove(lista_blocked, 0));
    }
    pthread_mutex_unlock(&mutex_blocked);

    // BLOCKED_SUSPENDED
    pthread_mutex_lock(&mutex_block_suspendido);
    while (!queue_is_empty(cola_block_suspendido)) {
        finalizar_pcb_por_bsod(queue_pop(cola_block_suspendido));
    }
    pthread_mutex_unlock(&mutex_block_suspendido);

    // READY_SUSPENDED
    pthread_mutex_lock(&mutex_ready_suspendido);
    while (list_size(cola_ready_suspendido) > 0) {
        finalizar_pcb_por_bsod(list_remove(cola_ready_suspendido, 0));
    }
    pthread_mutex_unlock(&mutex_ready_suspendido);

    // EXIT (los que ya habían terminado antes del BSOD, liberar igual)
    pthread_mutex_lock(&mutex_exit);
    while (!queue_is_empty(cola_exit)) {
        free(queue_pop(cola_exit));
    }
    pthread_mutex_unlock(&mutex_exit);

    log_error(logger, "## Kernel Scheduler finalizando por BSOD");
    printf("*** BSOD: Kernel Memory desconectado/memoria corrupta. Kernel Scheduler finalizando. ***\n");

    log_destroy(logger);
    exit(EXIT_FAILURE);
}
void* escuchar_eventos_memory(void* arg) {
    int32_t evento;

    while (1) {
        if (recv(fd_memory_compactacion, &evento, sizeof(int32_t), MSG_WAITALL) <= 0) {
            log_info(logger, "Se perdio el canal de eventos de Kernel Memory\n");
            break;
        }

        if (evento == OP_INICIO_COMPACTACION) {
    log_info(logger, "## Inicio de compactación");

    uint32_t pid_solicitante;
    recv(fd_memory_compactacion, &pid_solicitante, sizeof(uint32_t), MSG_WAITALL);

    int pendientes = 0;

    pthread_mutex_lock(&mutex_cpus_conectadas);
    for (int i = 0; i < list_size(cpus_conectadas); i++) {
        t_cpu_conectada* cpu = list_get(cpus_conectadas, i);
        pthread_mutex_lock(&cpu->mutex);
        if (cpu->exec_actual != NULL && cpu->exec_actual->pid != pid_solicitante) {
            pendientes++;
            uint32_t pid_desalojado = cpu->exec_actual->pid;
            pthread_mutex_unlock(&cpu->mutex);

            uint32_t* pid_heap = malloc(sizeof(uint32_t));
            *pid_heap = pid_desalojado;
            pthread_mutex_lock(&mutex_pids_compactacion);
            list_add(pids_desalojados_por_compactacion, pid_heap);
            pthread_mutex_unlock(&mutex_pids_compactacion);

            enviar_interrupcion(pid_desalojado);
        } else {
            pthread_mutex_unlock(&cpu->mutex);
        }
    }
    pthread_mutex_unlock(&mutex_cpus_conectadas);

    for (int i = 0; i < pendientes; i++) {
        sem_wait(&sem_cpu_libre);
    }

    int32_t ok = 0;
    send(fd_memory_compactacion, &ok, sizeof(int32_t), 0);

    for (int i = 0; i < pendientes; i++) {
        sem_post(&sem_cpu_libre);
    }

    log_info(logger, "## Fin de compactación");
}
        else if (evento == OP_MEMORIA_LIBERADA) {
    // Dispara el reintento de desuspensión: llegó de Kernel Memory,
    // no de "alguien entró a SUSP.READY".
    sem_post(&sem_ready_suspendido);
}else if (evento == OP_BSOD) {
    manejar_bsod();   // termina el proceso adentro, no hay return normal
}
    }

    return NULL;
}
t_pcb* sacar_mejor_candidato_ready_suspendido(void)
{
    pthread_mutex_lock(&mutex_ready_suspendido);

    t_pcb* mejor = NULL;
    int tamanio = list_size(cola_ready_suspendido);

    for (int i = 0; i < tamanio; i++) {
        t_pcb* actual = list_get(cola_ready_suspendido, i);

        if (mejor == NULL
            || actual->prioridad < mejor->prioridad
            || (actual->prioridad == mejor->prioridad
                && actual->hora_suspension < mejor->hora_suspension)) {
            mejor = actual;
        }
    }

    if (mejor != NULL) {
        list_remove_element(cola_ready_suspendido, mejor);
    }

    pthread_mutex_unlock(&mutex_ready_suspendido);

    return mejor;
}
void* aceptar_cpus(void* arg) {
    while (1) {
        int fd = accept(fd_escucha_cpu, NULL, NULL);
        if (fd == -1) continue;

        int32_t handshake;
        recv(fd, &handshake, sizeof(int32_t), MSG_WAITALL);
        int32_t ok = 0;
        send(fd, &ok, sizeof(int32_t), 0);

        uint32_t id_cpu;
        recv(fd, &id_cpu, sizeof(uint32_t), MSG_WAITALL);

        t_cpu_conectada* cpu = malloc(sizeof(t_cpu_conectada));
        cpu->id_cpu = id_cpu;
        cpu->fd_cpu = fd;
        cpu->fd_interrupt = -1; // se completa cuando llegue el canal de interrupción
        cpu->exec_actual = NULL;
        pthread_mutex_init(&cpu->mutex, NULL);

        pthread_mutex_lock(&mutex_cpus_conectadas);
        list_add(cpus_conectadas, cpu);
        pthread_mutex_unlock(&mutex_cpus_conectadas);

        log_info(logger, "## CPU %u Conectada", id_cpu);

        // un hilo escuchar_cpu por CPU, no uno global
        pthread_t hilo;
        pthread_create(&hilo, NULL, escuchar_cpu, cpu);
        pthread_detach(hilo);

        sem_post(&sem_cpu_libre); // una CPU más disponible
    }
    return NULL;
}

void* aceptar_interrupciones(void* arg) {
    while (1) {
        int fd = accept(fd_escucha_interrupt, NULL, NULL);
        if (fd == -1) continue;

        uint32_t id_cpu;
        recv(fd, &id_cpu, sizeof(uint32_t), MSG_WAITALL);

        pthread_mutex_lock(&mutex_cpus_conectadas);
        for (int i = 0; i < list_size(cpus_conectadas); i++) {
            t_cpu_conectada* cpu = list_get(cpus_conectadas, i);
            if (cpu->id_cpu == id_cpu) {
                cpu->fd_interrupt = fd;
                break;
            }
        }
        pthread_mutex_unlock(&mutex_cpus_conectadas);
    }
    return NULL;
}
// ==========================
// MAIN
// ==========================
int main(int argc, char* argv[]) {

    saludar("kernel_scheduler");
    logger = log_create("scheduler.log", "KERNEL_SCHEDULER", true, LOG_LEVEL_INFO);

if(logger == NULL){
    printf("No se pudo crear el logger\n");
    return EXIT_FAILURE;
}
   if (argc < 3) {
        log_info(logger, "Uso: %s [Archivo Config] [Path Proceso Inicial]\n", argv[0]);
        log_info(logger, "Ejemplo: %s scheduler.config /home/utnso/pruebas/proceso0.psc\n", argv[0]);
        return EXIT_FAILURE;
    }

    char* path_config = argv[1];
    //char* path_proceso_inicial = argv[2];

    cargar_config(path_config);
    log_info(logger, "Check config\n");
    iniciar_colas();
    iniciar_mutexes();
    iniciar_semaforos();

   
    
    //pthread_t hilo_memory;
    //pthread_create(&hilo_memory, NULL, escuchar_memory, NULL);
    //pthread_detach(hilo_memory);
    // ======================
    // SERVERS
    // ======================
    fd_escucha_io = inicServ("4445");
    fd_escucha_cpu = inicServ("4446");
    fd_escucha_interrupt = inicServ(PUERTO_INTERRUPT);
    fd_escucha_compactacion = inicServ(PUERTO_COMPACTACION);
    log_info(logger, "Servidor listo\n");
    // ======================
    // MEMORY
    // ======================
    fd_memory = creaConex(IP_MEMORY, "4444");

    if (fd_memory != -1) {
        handC(fd_memory, MODULO_KERNELSCHEDULER);
        log_info(logger, "## Conectado a Kernel Memory");
        // NUEVO: aceptar la conexión que Memory abre de vuelta
        // para pedir compactaciones.
        fd_memory_compactacion = accept(fd_escucha_compactacion, NULL, NULL);
        log_info(logger, "## Canal de compactación con Kernel Memory establecido");

        pthread_t hilo_eventos_memory;
        pthread_create(&hilo_eventos_memory, NULL, escuchar_eventos_memory, NULL);
        pthread_detach(hilo_eventos_memory);
    } else {
        log_info(logger, "ERROR: no se pudo conectar a Kernel Memory. Abortando.\n");
        return EXIT_FAILURE;
    }



    esperar_io();

       // ======================
    // CPUs (multi-CPU)
    // ======================
    log_info(logger, "Esperando conexiones de CPU...\n");

    pthread_t hilo_aceptar_cpus, hilo_aceptar_interrupciones;
    pthread_create(&hilo_aceptar_cpus, NULL, aceptar_cpus, NULL);
    pthread_detach(hilo_aceptar_cpus);
    pthread_create(&hilo_aceptar_interrupciones, NULL, aceptar_interrupciones, NULL);
    pthread_detach(hilo_aceptar_interrupciones);

    // ======================
    // PLANIFICADORES
    // ======================
    pthread_t hilo_lp;
    pthread_t hilo_cp;
    pthread_t hilo_mp;

    pthread_create(&hilo_lp, NULL, planificador_largo, NULL);
    pthread_create(&hilo_cp, NULL, planificador_corto, NULL);
    pthread_create(&hilo_mp,NULL,planificador_mediano,NULL);

    // ======================
    // PROCESOS DE PRUEBA
    // ======================
    // NOTA: se les asigna un path de ejemplo; reemplazar por los paths
    // reales de los pseudocodigos de prueba que uses. Antes esto no
    // existia y el path quedaba sin inicializar -> Kernel Memory no
    // tenia de donde leer el programa.
    
    for (int i = 2; i < argc; i++) {
        t_pcb* pcb = crear_pcb(i - 2, argv[i]);

        pthread_mutex_lock(&mutex_new);
        queue_push(cola_new, pcb);
        pthread_mutex_unlock(&mutex_new);

        sem_post(&sem_new);
    }

    while (1) {
        sleep(1);
    }
    log_destroy(logger);
    return 0;
}
