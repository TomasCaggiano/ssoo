#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <semaphore.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/socket.h>

#include <commons/collections/queue.h>
#include <commons/collections/list.h>
#include <commons/config.h>

#include <utils/connect.h>
#include <utils/hello.h>

#include "protocolo_cpu.h"
#include "protocolIO.h"



int sigue_en_block(uint32_t pid);
void* temporizador_suspension(void* argumento);
void solicitar_suspension(uint32_t pid);
void solicitar_desuspension(uint32_t pid);



// ==========================
// CONFIGURACION (leida de kernel.config)
// ==========================

typedef enum {
    ALGO_FIFO,
    ALGO_RR,
    ALGO_CMN
} t_algoritmo_global;

typedef struct
{
    uint32_t pid;
} t_args_suspension;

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

// ==========================
// ESTADOS
// ==========================

typedef enum {
    NEW,
    READY,
    EXEC,
    BLOCK,
    SUSPENDED_BLOCKED,
    SUSPENDED_READY,
    EXIT_STATE
} t_estado;

// ==========================
// PCB
// ==========================
typedef struct {
    uint32_t pid;
    t_estado estado;
    int prioridad;     // 0 en FIFO/RR; [0, cantidad_colas-1] en CMN
    char path[256];
    int cpu_asignada;  // id de la CPU que lo esta ejecutando (valido solo en EXEC)

    int suspension_confirmada;
    int io_finalizada;
    int desuspension_solicitada;

} t_pcb;

t_pcb* buscar_en_block(uint32_t pid);
void pasar_a_ready(t_pcb* pcb);

t_pcb* mover_block_a_suspended_blocked(
    uint32_t pid
);

t_pcb* mover_suspended_blocked_a_suspended_ready(
    uint32_t pid
);

t_pcb* sacar_de_suspended_ready(
    uint32_t pid
);

void solicitar_desuspension(uint32_t pid);



// ==========================
// COLAS
// ==========================
t_pcb* exec_actual = NULL;
pthread_mutex_t mutex_exec;

t_queue* cola_new;
t_queue* cola_exit;
t_queue** colas_prioridad; // array de tamanio cantidad_colas

t_list* lista_blocked;
pthread_mutex_t mutex_blocked;

t_list* lista_suspended_blocked;
t_list* lista_suspended_ready;

pthread_mutex_t mutex_suspended_blocked;
pthread_mutex_t mutex_suspended_ready;

// ==========================
// MUTEXES
// ==========================
pthread_mutex_t mutex_new;
pthread_mutex_t mutex_ready;
pthread_mutex_t mutex_exit;
pthread_mutex_t mutex_fd_memory;


// ==========================
// SEMAFOROS
// ==========================
sem_t sem_new;
sem_t sem_ready;
sem_t sem_cpu_libre;
sem_t sem_proceso_creado;

int32_t resultado_creacion = -1;
uint32_t pid_creado_confirmado = 0;

// ==========================
// SOCKETS
// ==========================
int fd_memory;

int fd_escucha_io;
int fd_escucha_cpu;
int fd_escucha_interrupt;

int fd_cpu;

int fd_io_stdin;
int fd_io_stdout;
int fd_io_sleep;


// La CPU conectada le informa su id por el canal de interrupcion; lo
// guardamos para loguear, pero como en este checkpoint manejamos una
// sola CPU conectada (fd_cpu unico, ver esperar_cpu()), alcanza con un
// solo fd de interrupcion tambien.
int fd_interrupt_cpu;
uint32_t id_cpu_conectada;

// ==========================
// LECTURA DE CONFIG
// ==========================

t_algoritmo_global parsear_algoritmo_global(char* str) {
    if (strcmp(str, "FIFO") == 0) return ALGO_FIFO;
    if (strcmp(str, "RR") == 0) return ALGO_RR;
    if (strcmp(str, "CMN") == 0) return ALGO_CMN;

    printf("ADVERTENCIA: PLANIFICATION_ALGORITHM='%s' desconocido, uso FIFO\n", str);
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
            printf("ADVERTENCIA: algoritmo de cola '%s' desconocido, uso FIFO\n", token);
            arr[cantidad] = ALGO_COLA_FIFO;
        }

        cantidad++;
        token = strtok(NULL, ",");
    }

    free(copia);
    *out = arr;
    return cantidad;
}

void cargar_config(const char* ruta_config)
{
    t_config* config = config_create(ruta_config);

    if(config == NULL)
    {
        printf(
            "ADVERTENCIA: no se pudo abrir %s, uso valores por defecto (FIFO, 1 cola)\n",
            ruta_config
        );

        algoritmo_global = ALGO_FIFO;
        cantidad_colas = 1;

        algoritmo_por_cola =
            malloc(sizeof(t_algoritmo_cola));

        algoritmo_por_cola[0] =
            ALGO_COLA_FIFO;

        rr_quantum_ms = 1000;
        desalojo_entre_colas = 0;
        suspension_timeout_ms = 35000;

        return;
    }

    if(config_has_property(
        config,
        "PLANIFICATION_ALGORITHM"))
    {
        algoritmo_global =
            parsear_algoritmo_global(
                config_get_string_value(
                    config,
                    "PLANIFICATION_ALGORITHM"
                )
            );
    }

    if(config_has_property(config, "RR_QUANTUM"))
    {
        rr_quantum_ms =
            config_get_int_value(
                config,
                "RR_QUANTUM"
            );
    }

    if(config_has_property(
        config,
        "QUEUE_PREEMPTION"))
    {
        char* valor =
            config_get_string_value(
                config,
                "QUEUE_PREEMPTION"
            );

        desalojo_entre_colas =
            strcmp(valor, "TRUE") == 0 ||
            strcmp(valor, "true") == 0;
    }

    if(config_has_property(
        config,
        "SUSPENSION_TIMEOUT"))
    {
        suspension_timeout_ms =
            config_get_int_value(
                config,
                "SUSPENSION_TIMEOUT"
            );
    }

    if(
        algoritmo_global == ALGO_CMN &&
        config_has_property(
            config,
            "QUEUES_ALGORITHMS"
        )
    )
    {
        char* raw =
            config_get_string_value(
                config,
                "QUEUES_ALGORITHMS"
            );

        cantidad_colas =
            parsear_lista_algoritmos(
                raw,
                &algoritmo_por_cola
            );

        if(cantidad_colas == 0)
        {
            printf(
                "ADVERTENCIA: QUEUES_ALGORITHMS vacio, uso 1 cola FIFO\n"
            );

            cantidad_colas = 1;

            algoritmo_por_cola =
                malloc(sizeof(t_algoritmo_cola));

            algoritmo_por_cola[0] =
                ALGO_COLA_FIFO;
        }
    }
    else
    {
        cantidad_colas = 1;

        algoritmo_por_cola =
            malloc(sizeof(t_algoritmo_cola));

        if(algoritmo_global == ALGO_RR)
        {
            algoritmo_por_cola[0] =
                ALGO_COLA_RR;
        }
        else
        {
            algoritmo_por_cola[0] =
                ALGO_COLA_FIFO;
        }
    }

    config_destroy(config);

    printf(
        "## Config cargada: algoritmo=%s, cantidad_colas=%d, quantum=%dms, desalojo=%s, suspension_timeout=%dms\n",
        algoritmo_global == ALGO_FIFO
            ? "FIFO"
            : algoritmo_global == ALGO_RR
                ? "RR"
                : "CMN",
        cantidad_colas,
        rr_quantum_ms,
        desalojo_entre_colas
            ? "TRUE"
            : "FALSE",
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

t_pcb* mover_block_a_suspended_blocked(
    uint32_t pid
)
{
    t_pcb* encontrado = NULL;

    pthread_mutex_lock(
        &mutex_blocked
    );

    for(
        int i = 0;
        i < list_size(lista_blocked);
        i++
    )
    {
        t_pcb* pcb =
            list_get(lista_blocked, i);

        if(pcb->pid == pid)
        {
            encontrado =
                list_remove(
                    lista_blocked,
                    i
                );

            break;
        }
    }

    pthread_mutex_unlock(
        &mutex_blocked
    );

    if(encontrado == NULL)
    {
        return NULL;
    }

    encontrado->estado =
        SUSPENDED_BLOCKED;

    encontrado->suspension_confirmada = 0;
    encontrado->io_finalizada = 0;
    encontrado->desuspension_solicitada = 0;

    pthread_mutex_lock(
        &mutex_suspended_blocked
    );

    list_add(
        lista_suspended_blocked,
        encontrado
    );

    pthread_mutex_unlock(
        &mutex_suspended_blocked
    );

    printf(
        "PID %u: BLOCK -> SUSPENDED_BLOCKED\n",
        pid
    );

    return encontrado;
}

t_pcb* mover_suspended_blocked_a_suspended_ready(
    uint32_t pid
)
{
    t_pcb* encontrado = NULL;
    int pedir_desuspension = 0;

    pthread_mutex_lock(
        &mutex_suspended_blocked
    );

    pthread_mutex_lock(
        &mutex_suspended_ready
    );

    for(
        int i = 0;
        i < list_size(lista_suspended_blocked);
        i++
    )
    {
        t_pcb* pcb =
            list_get(
                lista_suspended_blocked,
                i
            );

        if(pcb->pid == pid)
        {
            encontrado =
                list_remove(
                    lista_suspended_blocked,
                    i
                );

            break;
        }
    }

    if(encontrado != NULL)
    {
        encontrado->estado =
            SUSPENDED_READY;

        encontrado->io_finalizada = 1;

        if(
            encontrado->suspension_confirmada == 1 &&
            encontrado->desuspension_solicitada == 0
        )
        {
            encontrado->desuspension_solicitada = 1;
            pedir_desuspension = 1;
        }

        list_add(
            lista_suspended_ready,
            encontrado
        );
    }

    pthread_mutex_unlock(
        &mutex_suspended_ready
    );

    pthread_mutex_unlock(
        &mutex_suspended_blocked
    );

    if(encontrado != NULL)
    {
        printf(
            "PID %u: SUSPENDED_BLOCKED -> SUSPENDED_READY\n",
            pid
        );
    }

    if(pedir_desuspension == 1)
    {
        solicitar_desuspension(pid);
    }

    return encontrado;
}

t_pcb* sacar_de_suspended_ready(
    uint32_t pid
)
{
    t_pcb* encontrado = NULL;

    pthread_mutex_lock(
        &mutex_suspended_ready
    );

    for(
        int i = 0;
        i < list_size(lista_suspended_ready);
        i++
    )
    {
        t_pcb* pcb =
            list_get(
                lista_suspended_ready,
                i
            );

        if(pcb->pid == pid)
        {
            encontrado =
                list_remove(
                    lista_suspended_ready,
                    i
                );

            break;
        }
    }

    pthread_mutex_unlock(
        &mutex_suspended_ready
    );

    return encontrado;
}

// ==========================
// INIT DE ESTRUCTURAS
// ==========================
void iniciar_colas() {

    cola_new = queue_create();
    cola_exit = queue_create();

    colas_prioridad = malloc(sizeof(t_queue*) * cantidad_colas);
    for (int i = 0; i < cantidad_colas; i++) {
        colas_prioridad[i] = queue_create();
    }
}

void iniciar_mutexes() {
    pthread_mutex_init(&mutex_exec, NULL);
    pthread_mutex_init(&mutex_new, NULL);
    pthread_mutex_init(&mutex_ready, NULL);
    pthread_mutex_init(&mutex_exit, NULL);
    pthread_mutex_init(&mutex_fd_memory, NULL);

    lista_blocked = list_create();

    lista_suspended_blocked = list_create();
    lista_suspended_ready = list_create();

    pthread_mutex_init(
        &mutex_suspended_blocked,
        NULL
    );

    pthread_mutex_init(
        &mutex_suspended_ready,
        NULL
    );
    pthread_mutex_init(&mutex_blocked, NULL);
}

void destruir_sistema() {
    printf("Cerrando Kernel Scheduler...\n");
    exit(0);
}

void iniciar_semaforos() {
    sem_init(&sem_new, 0, 0);
    sem_init(&sem_ready, 0, 0);
    sem_init(&sem_cpu_libre, 0, 1);
    sem_init(&sem_proceso_creado, 0, 0);
}

void pasar_a_block(t_pcb* pcb)
{
    pcb->estado = BLOCK;

    pthread_mutex_lock(&mutex_blocked);
    list_add(lista_blocked, pcb);
    pthread_mutex_unlock(&mutex_blocked);

    printf("PID %u -> BLOCK\n", pcb->pid);

    t_args_suspension* args =
        malloc(sizeof(t_args_suspension));

    args->pid = pcb->pid;

    pthread_t hilo_suspension;

    pthread_create(
        &hilo_suspension,
        NULL,
        temporizador_suspension,
        args
    );

    pthread_detach(hilo_suspension);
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

    printf("\n");
    printf(
        "NEW: %d | READY: %d | BLOCK: %d | EXIT: %d\n",
        new_size, ready_size, block_size, exit_size
    );
    printf("\n");
}

// ==========================
// CREACION DE PCB
// ==========================
t_pcb* crear_pcb(uint32_t pid, const char* path) {

    t_pcb* pcb = malloc(sizeof(t_pcb));

    pcb->pid = pid;
    pcb->estado = NEW;
    pcb->prioridad = 0;
    pcb->cpu_asignada = -1;

    pcb->suspension_confirmada = 0;
    pcb->io_finalizada = 0;
    pcb->desuspension_solicitada = 0;
    strncpy(pcb->path, path, sizeof(pcb->path) - 1);
    pcb->path[sizeof(pcb->path) - 1] = '\0';

    printf("PCB %u creado (path=%s)\n", pid, pcb->path);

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
int avisar_proceso_creado(uint32_t pid, const char* path) {

    int32_t operacion = OP_CREAR_PROCESO;

    char buffer_path[256];
    memset(buffer_path, 0, sizeof(buffer_path));
    strncpy(buffer_path, path, sizeof(buffer_path) - 1);

    pthread_mutex_lock(&mutex_fd_memory);

    send(fd_memory, &operacion, sizeof(int32_t), 0);
    send(fd_memory, &pid, sizeof(uint32_t), 0);
    send(fd_memory, buffer_path, sizeof(buffer_path), 0);

    pthread_mutex_unlock(&mutex_fd_memory);

    sem_wait(&sem_proceso_creado);

    if(resultado_creacion != 0 ||pid_creado_confirmado != pid)
    {
    printf(
        "ERROR: Kernel Memory no pudo crear PID %u\n",
        pid
    );

    return -1;
}

    printf("## PID %u: aviso de creacion enviado a Kernel Memory (path=%s)\n", pid, buffer_path);

    // OP_CREAR_PROCESO no devuelve estado en el protocolo original de
    // Kernel Memory (revisar atender_cliente_memory): no hay recv aca
    // para no bloquearse esperando una respuesta que nunca llega.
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

    if (fd_interrupt_cpu == -1) {
        printf("ADVERTENCIA: se quiso interrumpir PID %u pero no hay canal de interrupcion activo\n", pid);
        return;
    }

    t_interrupcion msg;
    msg.pid = pid;

    send(fd_interrupt_cpu, &msg, sizeof(t_interrupcion), 0);

    printf("[INTERRUPT] Enviada orden de desalojo para PID %u\n", pid);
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

    pthread_mutex_lock(&mutex_exec);

    if (exec_actual != NULL &&
        nuevo->prioridad < exec_actual->prioridad) {

        printf("PREEMPT: PID %u (prioridad %d) desplaza a PID %u (prioridad %d)\n",
               nuevo->pid, nuevo->prioridad, exec_actual->pid, exec_actual->prioridad);

        desalojado = exec_actual;
    }

    pthread_mutex_unlock(&mutex_exec);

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

    pcb->estado = READY;

    verificar_desalojo(pcb);

    int prioridad = (pcb->prioridad >= 0 && pcb->prioridad < cantidad_colas) ? pcb->prioridad : 0;

    pthread_mutex_lock(&mutex_ready);
    queue_push(colas_prioridad[prioridad], pcb);
    pthread_mutex_unlock(&mutex_ready);

    printf("PID %u -> READY (prioridad %d)\n", pcb->pid, prioridad);

    sem_post(&sem_ready);
}

// ==========================
// EXIT
// ==========================
void pasar_a_exit(t_pcb* pcb) {

    pcb->estado = EXIT_STATE;

    pthread_mutex_lock(&mutex_exit);
    queue_push(cola_exit, pcb);
    pthread_mutex_unlock(&mutex_exit);

    printf("PID %u -> EXIT\n", pcb->pid);

    mostrar_colas();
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
void enviar_a_cpu(t_pcb* pcb) {

    pcb->estado = EXEC;
    pcb->cpu_asignada = (int) id_cpu_conectada;

    pthread_mutex_lock(&mutex_exec);
    exec_actual = pcb;
    pthread_mutex_unlock(&mutex_exec);

    printf("[CORTO PLAZO] PID %u -> EXEC\n", pcb->pid);

    send(fd_cpu, &pcb->pid, sizeof(uint32_t), 0);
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
} t_arg_quantum;

void* vigilar_quantum(void* arg) {
    t_arg_quantum* a = (t_arg_quantum*) arg;
    uint32_t pid_vigilado = a->pid;
    free(a);

    usleep(rr_quantum_ms * 1000);

    pthread_mutex_lock(&mutex_exec);
    int sigue_en_exec = (exec_actual != NULL && exec_actual->pid == pid_vigilado);
    pthread_mutex_unlock(&mutex_exec);

    if (sigue_en_exec) {
        printf("[QUANTUM] Vencido el quantum de PID %u\n", pid_vigilado);
        enviar_interrupcion(pid_vigilado);
    }
    // Si ya no esta en EXEC (termino antes, se bloqueo por IO, etc.) no
    // hacemos nada: la interrupcion ya no tiene sentido.

    return NULL;
}

void lanzar_vigilante_quantum_si_corresponde(t_pcb* pcb) {

    int es_rr = (algoritmo_global == ALGO_RR) || (algoritmo_global == ALGO_CMN && cola_es_rr(pcb->prioridad));

    if (!es_rr) return;

    t_arg_quantum* arg = malloc(sizeof(t_arg_quantum));
    arg->pid = pcb->pid;

    pthread_t hilo;
    pthread_create(&hilo, NULL, vigilar_quantum, arg);
    pthread_detach(hilo);
}

// ==========================
// ESCUCHAR CPU (protocolo unificado t_cpu_return)
// ==========================
void* escuchar_cpu(void* arg) {

    while (1) {

        t_cpu_return ret;

        if (recv(fd_cpu, &ret, sizeof(t_cpu_return), MSG_WAITALL) <= 0) {
            printf("ERROR: se perdio la conexion con la CPU. Hilo escuchar_cpu finalizando.\n");
            break;
        }

        t_pcb* pcb = NULL;

        pthread_mutex_lock(&mutex_exec);
        if (exec_actual != NULL && exec_actual->pid == ret.pid) {
            pcb = exec_actual;
            exec_actual = NULL;
        }
        pthread_mutex_unlock(&mutex_exec);

        if (pcb == NULL) {
            printf("ADVERTENCIA: la CPU devolvio PID %u pero no coincide con exec_actual\n", ret.pid);
            sem_post(&sem_cpu_libre);
            continue;
        }

        switch ((t_motivo_retorno) ret.motivo) {

            case MOTIVO_EXIT:
            case MOTIVO_ERROR_CONTEXTO:
            case MOTIVO_ERROR_FETCH:
                pasar_a_exit(pcb);
                sem_post(&sem_cpu_libre);
                break;

            case MOTIVO_BLOCK_IO: {
                // Justo despues de t_cpu_return con MOTIVO_BLOCK_IO, la CPU
                // manda un t_solicitud_io (y, si es STDOUT, el buffer de
                // datos a continuacion). Ver protocolo_cpu.h y ciclo_cpu en
                // cpu/main.c.
                t_solicitud_io solicitud;
                recv(fd_cpu, &solicitud, sizeof(t_solicitud_io), MSG_WAITALL);

                char* buffer_stdout = NULL;
                if (solicitud.tipo == IO_TIPO_STDOUT && solicitud.tamanio_datos > 0) {
                    buffer_stdout = malloc(solicitud.tamanio_datos);
                    recv(fd_cpu, buffer_stdout, solicitud.tamanio_datos, MSG_WAITALL);
                }

                pasar_a_block(pcb);

                // Reenviamos al modulo IO correspondiente EXACTAMENTE lo
                // que cada atender_* espera leer (ver stdin_io.c,
                // stdout_io.c, sleep_io.c):
                //   STDIN:  int pid, int cantidad
                //   SLEEP:  int pid, int milisegundos
                //   STDOUT: int pid, int size, <size bytes de buffer>
                // El codigo de operacion (op_code) se manda primero,
                // igual que antes, para que codIO.c (el dispatcher del
                // lado IO) sepa cual atender_* invocar.
                int pid_wire = (int) pcb->pid;

                switch ((t_io_tipo) solicitud.tipo) {
                    case IO_TIPO_STDIN: {
                        op_code codigo = IO_STDIN_OP;
                        int cantidad_wire = (int) solicitud.parametro_numerico;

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

                printf("PID %u enviado a modulo IO (tipo=%u)\n", pcb->pid, solicitud.tipo);

                sem_post(&sem_cpu_libre);
                break;
            }

            case MOTIVO_MEM_ALLOC:
            case MOTIVO_MEM_FREE:
                // La operacion de memoria ya fue resuelta por la CPU
                // contra Kernel Memory antes de devolver el PID: el
                // proceso simplemente vuelve a READY.
                pasar_a_ready(pcb);
                sem_post(&sem_cpu_libre);
                break;

            case MOTIVO_INTERRUPTED:
                // Confirmacion de que la CPU efectivamente desalojo al
                // proceso (por expropiacion de prioridad o fin de
                // quantum). Reencolamos AHORA, no en verificar_desalojo,
                // para no duplicar el PCB mientras la CPU todavia lo
                // tenia en ejecucion.
                pasar_a_ready(pcb);
                sem_post(&sem_cpu_libre);
                break;

            default:
                printf("ADVERTENCIA: motivo de retorno desconocido (%u) para PID %u\n", ret.motivo, ret.pid);
                pasar_a_exit(pcb);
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

    while (1) {

        int pid;
        int ok;

        if (recv(fd, &pid, sizeof(int), MSG_WAITALL) <= 0) {
            printf("Modulo IO (%s) desconectado\n", nombre);
            break;
        }

        if (recv(fd, &ok, sizeof(int), MSG_WAITALL) <= 0) {
            printf("Modulo IO (%s) desconectado a mitad de mensaje\n", nombre);
            break;
        }

        printf("IO (%s) finalizada PID %d\n", nombre, pid);

        t_pcb* pcb = buscar_en_block(
    (uint32_t) pid
);

if(pcb != NULL)
{
    /*
     * La IO terminó antes de que venciera
     * el tiempo de suspensión.
     */
    pasar_a_ready(pcb);
}
else
{
    /*
     * Puede que el proceso ya haya pasado
     * de BLOCK a SUSPENDED_BLOCKED.
     */
    t_pcb* pcb_suspendido =
        mover_suspended_blocked_a_suspended_ready(
            (uint32_t) pid
        );

    if(pcb_suspendido == NULL)
    {
        printf(
            "WARN: IO (%s) finalizada para PID %d, pero no estaba en BLOCK ni en SUSPENDED_BLOCKED\n",
            nombre,
            pid
        );
    }
}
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

    printf("Esperando IO STDIN...\n");
    fd_io_stdin = accept(fd_escucha_io, NULL, NULL);
    printf("STDIN conectado\n");
    recv(fd_io_stdin, &handshake, sizeof(int32_t), MSG_WAITALL);
    send(fd_io_stdin, &ok, sizeof(int32_t), 0);

    printf("Esperando IO STDOUT...\n");
    fd_io_stdout = accept(fd_escucha_io, NULL, NULL);
    printf("STDOUT conectado\n");
    recv(fd_io_stdout, &handshake, sizeof(int32_t), MSG_WAITALL);
    send(fd_io_stdout, &ok, sizeof(int32_t), 0);

    printf("Esperando IO SLEEP...\n");
    fd_io_sleep = accept(fd_escucha_io, NULL, NULL);
    printf("SLEEP conectado\n");
    recv(fd_io_sleep, &handshake, sizeof(int32_t), MSG_WAITALL);
    send(fd_io_sleep, &ok, sizeof(int32_t), 0);

    printf("Todos los IO conectados\n");

    lanzar_hilos_io();
}

// ==========================
// ESPERAR CONEXION DE INTERRUPCION DE LA CPU
// ==========================
// Debe llamarse DESPUES de inicServ(PUERTO_INTERRUPT) y ANTES (o en
// paralelo, pero antes de que la CPU intente conectar) de que la CPU
// arranque, ya que la CPU se conecta a este puerto en su propio main().
void esperar_interrupt_cpu() {

    printf("Esperando canal de interrupcion de la CPU...\n");

    fd_interrupt_cpu = accept(fd_escucha_interrupt, NULL, NULL);

    recv(fd_interrupt_cpu, &id_cpu_conectada, sizeof(uint32_t), MSG_WAITALL);

    printf("Canal de interrupcion conectado (CPU id=%u)\n", id_cpu_conectada);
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

            printf("[LARGO PLAZO] PID %u: NEW -> READY\n", pcb->pid);

            // Avisamos a Kernel Memory ANTES de pasarlo a READY: si la CPU
            // llega a pedir contexto/fetch antes de que el proceso exista
            // en Kernel Memory, va a fallar.
            if(
        avisar_proceso_creado(pcb->pid,pcb->path) == 0)
        {   
            pasar_a_ready(pcb);
        }
        else
        {
            pasar_a_exit(pcb);
        }
        }
    }

    return NULL;
}

// ==========================
// CORTO PLAZO
// ==========================
void* planificador_corto(void* arg) {

    while (1) {

        sem_wait(&sem_ready);
        sem_wait(&sem_cpu_libre);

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

void* escuchar_memory(void* arg)
{
    int32_t evento;

    while(1)
    {
        if(
            recv(
                fd_memory,
                &evento,
                sizeof(int32_t),
                MSG_WAITALL
            ) <= 0
        )
        {
            printf(
                "Se perdio la conexion con Kernel Memory\n"
            );

            break;
        }

        if(evento == 1)
        {
            printf(
                "## BSOD detectado en MEMORY\n"
            );

            destruir_sistema();
        }
        else if(evento == OP_CREAR_PROCESO)
        {
            recv(
                fd_memory,
                &pid_creado_confirmado,
                sizeof(uint32_t),
                MSG_WAITALL
            );

            recv(
                fd_memory,
                &resultado_creacion,
                sizeof(int32_t),
                MSG_WAITALL
            );

            printf(
                "## Confirmacion de creacion recibida para PID %u\n",
                pid_creado_confirmado
            );

            sem_post(&sem_proceso_creado);
        }
        else if(evento == OP_SUSPENDER_PROCESO)
        {
            uint32_t pid;
            int32_t resultado;
            int pedir_desuspension = 0;
            int encontrado = 0;

            recv(
                fd_memory,
                &pid,
                sizeof(uint32_t),
                MSG_WAITALL
            );

            recv(
                fd_memory,
                &resultado,
                sizeof(int32_t),
                MSG_WAITALL
            );

            if(resultado == 0)
            {
                /*
                * Primero buscamos al proceso en
                * SUSPENDED_BLOCKED.
                */
                pthread_mutex_lock(
                    &mutex_suspended_blocked
                );

                for(
                    int i = 0;
                    i < list_size(lista_suspended_blocked);
                    i++
                )
                {
                    t_pcb* pcb =
                        list_get(
                            lista_suspended_blocked,
                            i
                        );

                    if(pcb->pid == pid)
                    {
                        pcb->suspension_confirmada = 1;
                        encontrado = 1;
                        break;
                    }
                }

                pthread_mutex_unlock(
                    &mutex_suspended_blocked
                );

                /*
                * Si la IO ya terminó, el proceso puede
                * estar en SUSPENDED_READY.
                */
                if(encontrado == 0)
                {
                    pthread_mutex_lock(
                        &mutex_suspended_ready
                    );

                    for(
                        int i = 0;
                        i < list_size(lista_suspended_ready);
                        i++
                    )
                    {
                        t_pcb* pcb =
                            list_get(
                                lista_suspended_ready,
                                i
                            );

                        if(pcb->pid == pid)
                        {
                            pcb->suspension_confirmada = 1;

                            if(
                                pcb->desuspension_solicitada == 0
                            )
                            {
                                pcb->desuspension_solicitada = 1;
                                pedir_desuspension = 1;
                            }

                            encontrado = 1;
                            break;
                        }
                    }

                    pthread_mutex_unlock(
                        &mutex_suspended_ready
                    );
                }

                printf(
                    "## Confirmacion de suspension recibida para PID %u\n",
                    pid
                );

                if(pedir_desuspension == 1)
                {
                    solicitar_desuspension(pid);
                }
            }
            else
            {
                printf(
                    "## Error suspendiendo PID %u en Kernel Memory\n",
                    pid
                );
            }
        }
        else if(evento == OP_DESUSPENDER_PROCESO)
        {
            uint32_t pid;
            int32_t resultado;

            recv(
                fd_memory,
                &pid,
                sizeof(uint32_t),
                MSG_WAITALL
            );

            recv(
                fd_memory,
                &resultado,
                sizeof(int32_t),
                MSG_WAITALL
            );

            if(resultado == 0)
            {
                t_pcb* pcb =
                    sacar_de_suspended_ready(pid);

                if(pcb != NULL)
                {
                    pcb->suspension_confirmada = 0;
                    pcb->io_finalizada = 0;
                    pcb->desuspension_solicitada = 0;

                    printf(
                        "## Confirmacion de desuspension recibida para PID %u\n",
                        pid
                    );

                    printf(
                        "PID %u: SUSPENDED_READY -> READY\n",
                        pid
                    );

                    pasar_a_ready(pcb);
                }
                else
                {
                    printf(
                        "WARN: Memory desuspendio PID %u, pero no estaba en SUSPENDED_READY\n",
                        pid
                    );
                }
            }
            else
            {
                /*
                * Permitimos volver a intentar la desuspensión.
                */
                pthread_mutex_lock(
                    &mutex_suspended_ready
                );

                for(
                    int i = 0;
                    i < list_size(lista_suspended_ready);
                    i++
                )
                {
                    t_pcb* pcb =
                        list_get(
                            lista_suspended_ready,
                            i
                        );

                    if(pcb->pid == pid)
                    {
                        pcb->desuspension_solicitada = 0;
                        break;
                    }
                }

                pthread_mutex_unlock(
                    &mutex_suspended_ready
                );

                printf(
                    "## Error desuspendiendo PID %u en Kernel Memory\n",
                    pid
                );
            }
        }
        else
        {
            printf(
                "## Evento desconocido recibido desde Memory: %d\n",
                evento
            );
        }
    }

    return NULL;
}

// ==========================
// MAIN
// ==========================
int main(int argc, char* argv[]) {

    saludar("kernel_scheduler");

    if(argc < 2)
    {
        printf(
            "Uso: ./bin/kernel_scheduler <archivo_config>\n"
        );

        return EXIT_FAILURE;
    }

    cargar_config(argv[1]);

    iniciar_colas();
    iniciar_mutexes();
    iniciar_semaforos();

    fd_interrupt_cpu = -1;

    // ======================
    // MEMORY
    // ======================
    fd_memory = creaConex("127.0.0.1", "4444");

    if (fd_memory != -1) {
        handC(fd_memory, MODULO_KERNELSCHEDULER);
        printf("Conectado a MEMORY\n");
    } else {
        printf("ERROR: no se pudo conectar a Kernel Memory. Abortando.\n");
        return EXIT_FAILURE;
    }

    pthread_t hilo_memory;
    pthread_create(&hilo_memory, NULL, escuchar_memory, NULL);
    pthread_detach(hilo_memory);

    // ======================
    // SERVERS
    // ======================
    fd_escucha_io = inicServ("4445");
    fd_escucha_cpu = inicServ("4446");
    fd_escucha_interrupt = inicServ(PUERTO_INTERRUPT);

    printf("Servidor listo\n");

    esperar_io();

    // ======================
    // CPU
    // ======================
    printf("Esperando CPU...\n");

    fd_cpu = accept(fd_escucha_cpu, NULL, NULL);

    printf("CPU conectada\n");

    int32_t handshake;
    recv(fd_cpu, &handshake, sizeof(int32_t), MSG_WAITALL);

    int32_t ok = 0;
    send(fd_cpu, &ok, sizeof(int32_t), 0);

    // El canal de interrupcion se conecta DESPUES del canal principal de
    // la CPU (mismo orden en que la CPU lo hace en su main()).
    esperar_interrupt_cpu();

    // ======================
    // HILO CPU
    // ======================
    pthread_t hilo_cpu;
    pthread_create(&hilo_cpu, NULL, escuchar_cpu, NULL);
    pthread_detach(hilo_cpu);

    // ======================
    // PLANIFICADORES
    // ======================
    pthread_t hilo_lp;
    pthread_t hilo_cp;

    pthread_create(&hilo_lp, NULL, planificador_largo, NULL);
    pthread_create(&hilo_cp, NULL, planificador_corto, NULL);

    // ======================
    // PROCESOS DE PRUEBA
    // ======================
    // NOTA: se les asigna un path de ejemplo; reemplazar por los paths
    // reales de los pseudocodigos de prueba que uses. Antes esto no
    // existia y el path quedaba sin inicializar -> Kernel Memory no
    // tenia de donde leer el programa.
    t_pcb* p0 = crear_pcb(
    0,
    "/home/utnso/Desktop/tpssoo/tp-2026-1c-Culto-Testigos-de-Fiorante/kernel_memory/proceso0.psc"
    );

    t_pcb* p1 = crear_pcb(
    1,
    "/home/utnso/Desktop/tpssoo/tp-2026-1c-Culto-Testigos-de-Fiorante/kernel_memory/proceso1.psc"
    );

    t_pcb* p2 = crear_pcb(
    2,
    "/home/utnso/Desktop/tpssoo/tp-2026-1c-Culto-Testigos-de-Fiorante/kernel_memory/proceso2.psc"
    );

    pthread_mutex_lock(&mutex_new);
    queue_push(cola_new, p0);
    queue_push(cola_new, p1);
    queue_push(cola_new, p2);
    pthread_mutex_unlock(&mutex_new);

    sem_post(&sem_new);
    sem_post(&sem_new);
    sem_post(&sem_new);

    while (1) {
        sleep(1);
    }

    return 0;
}

int sigue_en_block(uint32_t pid)
{
    int encontrado = 0;

    pthread_mutex_lock(&mutex_blocked);

    for(int i = 0; i < list_size(lista_blocked); i++)
    {
        t_pcb* pcb = list_get(lista_blocked, i);

        if(pcb->pid == pid)
        {
            encontrado = 1;
            break;
        }
    }

    pthread_mutex_unlock(&mutex_blocked);

    return encontrado;
}

void solicitar_suspension(uint32_t pid)
{
    int32_t operacion = OP_SUSPENDER_PROCESO;

    pthread_mutex_lock(&mutex_fd_memory);

    send(
        fd_memory,
        &operacion,
        sizeof(int32_t),
        0
    );

    send(
        fd_memory,
        &pid,
        sizeof(uint32_t),
        0
    );

    pthread_mutex_unlock(&mutex_fd_memory);

    printf(
        "PID %u: solicitud de suspension enviada a Kernel Memory\n",
        pid
    );
}

void solicitar_desuspension(uint32_t pid)
{
    int32_t operacion =
        OP_DESUSPENDER_PROCESO;

    pthread_mutex_lock(
        &mutex_fd_memory
    );

    send(
        fd_memory,
        &operacion,
        sizeof(int32_t),
        0
    );

    send(
        fd_memory,
        &pid,
        sizeof(uint32_t),
        0
    );

    pthread_mutex_unlock(
        &mutex_fd_memory
    );

    printf(
        "PID %u: solicitud de desuspension enviada a Kernel Memory\n",
        pid
    );
}

void* temporizador_suspension(void* argumento)
{
    t_args_suspension* args =
        (t_args_suspension*) argumento;

    uint32_t pid = args->pid;

    free(args);

    usleep(
        suspension_timeout_ms * 1000
    );

    t_pcb* pcb_suspendido =
        mover_block_a_suspended_blocked(pid);

    if(pcb_suspendido != NULL)
    {
        printf(
            "PID %u supero el tiempo de suspension\n",
            pid
        );

        solicitar_suspension(pid);
    }
    else
    {
        printf(
            "PID %u se desbloqueo antes del tiempo de suspension\n",
            pid
        );
    }

    return NULL;
}