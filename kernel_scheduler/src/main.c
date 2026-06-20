#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <semaphore.h>
#include <unistd.h>
#include <stdint.h>

#include <commons/collections/queue.h>
#include <commons/collections/list.h>

#include <utils/connect.h>
#include <utils/hello.h>

#define MAX_PRIORIDAD 10
int quantum = 3;
int cantidad_prioridades = MAX_PRIORIDAD;

// Lista de PCBs bloqueados (esperando IO) y su mutex.
// NOTA: se inicializan en main(), ANTES de crear cualquier hilo,
// para evitar la condicion de carrera donde otro hilo los use
// antes de que escuchar_io() los inicialice.
t_list* lista_blocked;
pthread_mutex_t mutex_blocked;

// ==========================
// ESTADOS
// ==========================

typedef enum {

    NEW,
    READY,
    EXEC,
    BLOCK,
    EXIT_STATE

} t_estado;
typedef enum {
    FIFO,
    RR,
    MLFQ
} t_algoritmo;
t_algoritmo algoritmo = FIFO;

// ==========================
// PCB
// ==========================
typedef struct {
    int pid;
    t_estado estado;
    int prioridad;
} t_pcb;
t_pcb* buscar_en_block(int pid);
void pasar_a_ready(t_pcb* pcb);
typedef struct {
    char* nombre;
    t_pcb* owner;
    t_queue* bloqueados;
} t_mutex;
// ==========================
// COLAS
// ==========================
t_pcb* exec_actual = NULL;
pthread_mutex_t mutex_exec;
t_queue* cola_new;
t_queue* cola_exit;
t_queue* colas_prioridad[MAX_PRIORIDAD];
// ==========================
// MUTEXES
// ==========================

pthread_mutex_t mutex_new;
pthread_mutex_t mutex_ready;
pthread_mutex_t mutex_exit;

// ==========================
// SEMAFOROS
// ==========================

sem_t sem_new;
sem_t sem_ready;
sem_t sem_cpu_libre;

// ==========================
// SOCKETS
// ==========================

int fd_memory;

int fd_escucha_io;
int fd_escucha_cpu;

int fd_cpu;

int fd_io_stdin;
int fd_io_stdout;
int fd_io_sleep;

// ==========================
// BUSCAR EN BLOCKED
// ==========================
// FIX (bug #1): esta funcion estaba declarada pero nunca implementada,
// lo cual hacia que el archivo no linkeara. Busca un PCB por pid dentro
// de lista_blocked, lo remueve de la lista si lo encuentra y lo retorna.
t_pcb* buscar_en_block(int pid) {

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
// INIT
// ==========================
void* escuchar_io(void* arg) {

    // FIX (bug #2): la inicializacion de lista_blocked y mutex_blocked
    // se movio a main(), antes de lanzar cualquier hilo. Aca ya no se
    // inicializan, solo se usan.
    while (1) {

        int pid;

        if (recv(fd_io_stdout, &pid, sizeof(int), MSG_WAITALL) <= 0) {
            break;
        }

        printf("IO finalizada PID %d\n", pid);

        t_pcb* pcb = buscar_en_block(pid);

        if (pcb != NULL) {
            pasar_a_ready(pcb);
        } else {
            printf("WARN: IO finalizada para PID %d pero no estaba en BLOCK\n", pid);
        }
    }

    return NULL;
}
void iniciar_colas() {

    cola_new = queue_create();
    cola_exit = queue_create();

    for (int i = 0; i < MAX_PRIORIDAD; i++) {
        colas_prioridad[i] = queue_create();
    }
}

void iniciar_mutexes() {
    pthread_mutex_init(&mutex_exec, NULL);
    pthread_mutex_init(&mutex_new, NULL);
    pthread_mutex_init(&mutex_ready, NULL);
    pthread_mutex_init(&mutex_exit, NULL);

    // FIX (bug #2): inicializacion de lista_blocked / mutex_blocked
    // movida aca, antes de que arranque ningun hilo.
    lista_blocked = list_create();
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
}
void pasar_a_block(t_pcb* pcb) {

    pcb->estado = BLOCK;

    pthread_mutex_lock(&mutex_blocked);
    list_add(lista_blocked, pcb);
    pthread_mutex_unlock(&mutex_blocked);

    printf("PID %d -> BLOCK\n", pcb->pid);
}

// ==========================
// MOSTRAR COLAS
// ==========================

void mostrar_colas() {

    // FIX (bug #7): se toman los mutexes correspondientes antes de leer
    // el tamanio de cada cola/lista, para evitar lecturas inconsistentes
    // mientras otro hilo esta empujando/sacando elementos. Tambien se
    // corrige que se mostraba el tamanio de colas que ya no se usan
    // (cola_ready/cola_block no existen mas); ahora se suma el tamanio
    // real de colas_prioridad[] y de lista_blocked.

    int new_size, ready_size, block_size, exit_size;

    pthread_mutex_lock(&mutex_new);
    new_size = queue_size(cola_new);
    pthread_mutex_unlock(&mutex_new);

    pthread_mutex_lock(&mutex_ready);
    ready_size = 0;
    for (int i = 0; i < MAX_PRIORIDAD; i++) {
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
        new_size,
        ready_size,
        block_size,
        exit_size
    );

    printf("\n");
}

// ==========================
// PCB
// ==========================
t_pcb* crear_pcb(int pid) {

    t_pcb* pcb = malloc(sizeof(t_pcb));

    pcb->pid = pid;
    pcb->estado = NEW;
    pcb->prioridad = 0;

    printf("PCB %d creado\n", pid);

    return pcb;
}
// ==========================
// READY
// ==========================

// FIX (bug #4 y #5): verificar_desalojo ya NO llama a pasar_a_ready()
// mientras sostiene mutex_exec. Antes, si habia preemption, se llamaba
// recursivamente a pasar_a_ready(exec_actual) con mutex_exec todavia
// tomado, y esa llamada volvia a entrar a verificar_desalojo() que
// intentaba tomar mutex_exec de nuevo -> DEADLOCK (mutex no recursivo).
//
// Ahora: se libera mutex_exec antes de reencolar al proceso desalojado,
// y ademas se hace sem_post(&sem_cpu_libre) para liberar el "token" de
// CPU libre que se estaba perdiendo en cada preemption (bug #5). Sin
// ese sem_post, el corto plazo dejaba de poder despachar procesos luego
// de la primera preemption, porque sem_cpu_libre solo se liberaba en
// escuchar_cpu() cuando un proceso terminaba, nunca cuando era desalojado.
void verificar_desalojo(t_pcb* nuevo) {

    t_pcb* desalojado = NULL;

    pthread_mutex_lock(&mutex_exec);

    if (exec_actual != NULL &&
        nuevo->prioridad < exec_actual->prioridad) {

        printf("PREEMPT: PID %d desplaza a PID %d\n",
               nuevo->pid, exec_actual->pid);

        desalojado = exec_actual;
        exec_actual = NULL;
    }

    pthread_mutex_unlock(&mutex_exec);

    if (desalojado != NULL) {

        desalojado->estado = READY;

        // Reencolar SIN mutex_exec tomado.
        pthread_mutex_lock(&mutex_ready);
        queue_push(colas_prioridad[desalojado->prioridad], desalojado);
        pthread_mutex_unlock(&mutex_ready);

        printf("PID %d -> READY (prioridad %d) [por preemption]\n",
               desalojado->pid, desalojado->prioridad);

        sem_post(&sem_ready);

        // Liberar el token de CPU que el proceso desalojado tenia tomado.
        sem_post(&sem_cpu_libre);

        // NOTA: aca tambien deberiamos avisarle a la CPU real que
        // desaloje/interrumpa al proceso (ej. mandar una señal o un
        // mensaje por fd_cpu). Esto no estaba implementado en el
        // original y se deja como TODO, ya que requiere protocolo
        // adicional con el modulo CPU.
    }
}

void pasar_a_ready(t_pcb* pcb) {

    pcb->estado = READY;

    verificar_desalojo(pcb);

    pthread_mutex_lock(&mutex_ready);

    queue_push(colas_prioridad[pcb->prioridad], pcb);

    pthread_mutex_unlock(&mutex_ready);

    printf("PID %d -> READY (prioridad %d)\n", pcb->pid, pcb->prioridad);

    sem_post(&sem_ready);
}

// ==========================
// EXIT
// ==========================

void pasar_a_exit(t_pcb* pcb) {

    pcb->estado = EXIT_STATE;

    pthread_mutex_lock(&mutex_exit);

    queue_push(
        cola_exit,
        pcb
    );

    pthread_mutex_unlock(&mutex_exit);

    printf(
        "PID %d -> EXIT\n",
        pcb->pid
    );

    mostrar_colas();
}

// ==========================
// SACAR READY
// ==========================

t_pcb* sacar_de_ready() {

    pthread_mutex_lock(&mutex_ready);

    for (int i = 0; i < MAX_PRIORIDAD; i++) {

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
// ENVIAR CPU
// ==========================

void enviar_a_cpu(t_pcb* pcb) {

    pcb->estado = EXEC;

    pthread_mutex_lock(&mutex_exec);
    exec_actual = pcb;
    pthread_mutex_unlock(&mutex_exec);

    printf("[CORTO PLAZO] PID %d -> EXEC\n", pcb->pid);

    send(fd_cpu, &pcb->pid, sizeof(uint32_t), 0);
}

// ==========================
// ESCUCHAR CPU
// ==========================

void* escuchar_cpu(void* arg) {

    while (1) {

        uint32_t pid;

        if (recv(fd_cpu, &pid, sizeof(uint32_t), MSG_WAITALL) <= 0) {
            // FIX (menor): se agrega log explicito de que se perdio
            // la conexion con la CPU, en vez de morir en silencio.
            printf("ERROR: se perdio la conexion con la CPU. Hilo escuchar_cpu finalizando.\n");
            break;
        }

        pthread_mutex_lock(&mutex_exec);

        if (exec_actual != NULL && exec_actual->pid == pid) {
            pasar_a_exit(exec_actual);
            exec_actual = NULL;
        }

        pthread_mutex_unlock(&mutex_exec);

        sem_post(&sem_cpu_libre);
    }

    return NULL;
}
// ==========================
// ESPERAR IO
// ==========================

void esperar_io() {

    int32_t handshake;
    int32_t ok = 0;

    // STDIN
    printf("Esperando IO STDIN...\n");

    fd_io_stdin = accept(fd_escucha_io, NULL, NULL);

    printf("STDIN conectado\n");

    recv(fd_io_stdin, &handshake, sizeof(int32_t), MSG_WAITALL);

    send(fd_io_stdin, &ok, sizeof(int32_t), 0);

    // STDOUT
    printf("Esperando IO STDOUT...\n");

    fd_io_stdout = accept(fd_escucha_io, NULL, NULL);

    printf("STDOUT conectado\n");

    recv(fd_io_stdout, &handshake, sizeof(int32_t), MSG_WAITALL);

    send(fd_io_stdout, &ok, sizeof(int32_t), 0);

    // SLEEP
    printf("Esperando IO SLEEP...\n");

    fd_io_sleep = accept(fd_escucha_io, NULL, NULL);

    printf("SLEEP conectado\n");

    recv(fd_io_sleep, &handshake, sizeof(int32_t), MSG_WAITALL);

    send(fd_io_sleep, &ok, sizeof(int32_t), 0);

    printf("Todos los IO conectados\n");
}

// ==========================
// LARGO PLAZO
// ==========================

void* planificador_largo(void* arg) {

    while(1) {

        sem_wait(&sem_new);

        pthread_mutex_lock(&mutex_new);

        t_pcb* pcb =
            queue_pop(cola_new);

        pthread_mutex_unlock(&mutex_new);

        if(pcb != NULL) {

            printf(
                "[LARGO PLAZO] "
            );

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

        sem_wait(&sem_ready);
        sem_wait(&sem_cpu_libre);

        t_pcb* pcb = sacar_de_ready();

        if (pcb != NULL) {

            enviar_a_cpu(pcb);

            // RR: simular quantum (si aplica)
            if (algoritmo == RR) {
                usleep(quantum * 1000);
            }
        } else {
            // FIX (menor): si por alguna razon sacar_de_ready() no
            // devuelve nada (drift entre sem_ready y las colas reales,
            // ver bug #8 del analisis), liberamos sem_cpu_libre para
            // no perder el token de CPU libre y quedar bloqueados
            // innecesariamente en la proxima vuelta.
            sem_post(&sem_cpu_libre);
        }
    }

    return NULL;
}

void* escuchar_memory(void* arg) {

    int32_t evento;

    while (1) {

        if (recv(fd_memory, &evento, sizeof(int32_t), MSG_WAITALL) <= 0) {
            break;
        }

        if (evento == 1) { 
            printf("## BSOD detectado en MEMORY\n");
            destruir_sistema();
        }
    }

    return NULL;
}
// ==========================
// MAIN
// ==========================

int main(int argc, char* argv[]) {

    saludar("kernel_scheduler");

    // FIX (bug #2): iniciar_mutexes() ahora tambien inicializa
    // lista_blocked y mutex_blocked, y se llama ANTES de crear
    // cualquier hilo (incluido escuchar_io). Esto elimina la
    // condicion de carrera donde un hilo podia usar lista_blocked
    // o mutex_blocked antes de que existieran.
    iniciar_colas();
    iniciar_mutexes();
    iniciar_semaforos();

    pthread_t hilo_memory;
    pthread_create(&hilo_memory, NULL, escuchar_memory, NULL);
    pthread_detach(hilo_memory);

    pthread_t hilo_io;
    pthread_create(&hilo_io, NULL, escuchar_io, NULL);
    pthread_detach(hilo_io);

    // ======================
    // MEMORY
    // ======================

    fd_memory =
        creaConex(
            "127.0.0.1",
            "4444"
        );

    if(fd_memory != -1) {

        handC(
            fd_memory,
            MODULO_KERNELSCHEDULER
        );

        printf(
            "Conectado a MEMORY\n"
        );
    }

    // ======================
    // SERVER IO
    // ======================

    fd_escucha_io =
        inicServ("4445");

    fd_escucha_cpu =
        inicServ("4446");

    printf(
        "Servidor listo\n"
    );

    esperar_io();

    // ======================
    // CPU
    // ======================

    printf(
        "Esperando CPU...\n"
    );

    fd_cpu = accept(
        fd_escucha_cpu,
        NULL,
        NULL
    );

    printf(
        "CPU conectada\n"
    );

    int32_t handshake;

    recv(
        fd_cpu,
        &handshake,
        sizeof(int32_t),
        MSG_WAITALL
    );

    int32_t ok = 0;

    send(
        fd_cpu,
        &ok,
        sizeof(int32_t),
        0
    );

    // ======================
    // HILO CPU
    // ======================

    pthread_t hilo_cpu;

    pthread_create(
        &hilo_cpu,
        NULL,
        escuchar_cpu,
        NULL
    );

    pthread_detach(hilo_cpu);

    // ======================
    // PLANIFICADORES
    // ======================

    pthread_t hilo_lp;
    pthread_t hilo_cp;

    pthread_create(
        &hilo_lp,
        NULL,
        planificador_largo,
        NULL
    );

    pthread_create(
        &hilo_cp,
        NULL,
        planificador_corto,
        NULL
    );

    // ======================
    // PROCESOS TEST
    // ======================

    t_pcb* p0 = crear_pcb(0);
    t_pcb* p1 = crear_pcb(1);
    t_pcb* p2 = crear_pcb(2);

    pthread_mutex_lock(&mutex_new);

    queue_push(cola_new, p0);
    queue_push(cola_new, p1);
    queue_push(cola_new, p2);

    pthread_mutex_unlock(&mutex_new);

    sem_post(&sem_new);
    sem_post(&sem_new);
    sem_post(&sem_new);

    while(1) {

        sleep(1);
    }

    return 0;
}