#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <semaphore.h>
#include <unistd.h>

#include <commons/collections/queue.h>

#include <utils/connect.h>
#include <utils/hello.h>

#define FIFO 0
#define RR 1

#define QUANTUM 3

// ==========================
// PROTOTIPOS
// ==========================

void* io_fake(void* arg);
void* planificador_largo(void* arg);
void* planificador_corto(void* arg);
void* timer_quantum(void* arg);

void mostrar_colas();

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

// ==========================
// PCB
// ==========================

typedef struct {

    int pid;

    t_estado estado;

    int quantum;

} t_pcb;

// ==========================
// MUTEX KERNEL
// ==========================

typedef struct {

    char* nombre;

    t_pcb* owner;
    t_queue* bloqueados;

} t_mutex_kernel;

// ==========================
// COLAS
// ==========================

t_queue* cola_new;
t_queue* cola_ready;
t_queue* cola_block;
t_queue* cola_exit;

// ==========================
// MUTEXES COLAS
// ==========================

pthread_mutex_t mutex_new;
pthread_mutex_t mutex_ready;
pthread_mutex_t mutex_block;
pthread_mutex_t mutex_exit;

// ==========================
// SEMAFOROS
// ==========================

sem_t sem_new;
sem_t sem_ready;
sem_t sem_cpu_libre;

// ==========================
// CONFIG
// ==========================

int algoritmo = RR;

// ==========================
// SOCKETS
// ==========================

int fd_memory;
int fd_escucha;
int fd_cpu = -1;

// ==========================
// INIT
// ==========================

void iniciar_colas() {

    cola_new = queue_create();
    cola_ready = queue_create();
    cola_block = queue_create();
    cola_exit = queue_create();
}

void iniciar_mutexes() {

    pthread_mutex_init(&mutex_new, NULL);
    pthread_mutex_init(&mutex_ready, NULL);
    pthread_mutex_init(&mutex_block, NULL);
    pthread_mutex_init(&mutex_exit, NULL);
}

void iniciar_semaforos() {

    sem_init(&sem_new, 0, 0);
    sem_init(&sem_ready, 0, 0);
    sem_init(&sem_cpu_libre, 0, 1);
}

// ==========================
// MOSTRAR COLAS
// ==========================

void mostrar_colas() {

    printf("\n");

    printf("NEW: %d | ",
        queue_size(cola_new));

    printf("READY: %d | ",
        queue_size(cola_ready));

    printf("BLOCK: %d | ",
        queue_size(cola_block));

    printf("EXIT: %d\n",
        queue_size(cola_exit));

    printf("\n");
}
void sacar_de_block(t_pcb* pcb) {

    t_queue* aux = queue_create();

    while(!queue_is_empty(cola_block)) {

        t_pcb* actual = queue_pop(cola_block);

        if(actual->pid != pcb->pid) {

            queue_push(aux, actual);
        }
    }

    while(!queue_is_empty(aux)) {

        queue_push(
            cola_block,
            queue_pop(aux)
        );
    }

    queue_destroy(aux);
}
// ==========================
// PCB
// ==========================

t_pcb* crear_pcb(int pid) {

    t_pcb* pcb = malloc(sizeof(t_pcb));

    if(pcb == NULL) {
        printf("ERROR MALLOC\n");
        return NULL;
    }

    pcb->pid = pid;
    pcb->estado = NEW;
    pcb->quantum = QUANTUM;

    printf("PCB %d creado\n", pid);

    // Avisamos a Kernel Memory que se creo un proceso nuevo
    // mandamos el codigo de operacion primero
    int32_t operacion = OP_CREAR_PROCESO;
    send(fd_memory, &operacion, sizeof(int32_t), 0);

    // Mandamos el PID
    uint32_t pid_uint = (uint32_t) pid;
    send(fd_memory, &pid_uint, sizeof(uint32_t), 0);

    // Mandamos el path del archivo hardcodeado por ahora
    char path[256];
    snprintf(path, 256, "proceso%d.psc", pid);
    send(fd_memory, path, 256, 0);

    return pcb;
}

// ==========================
// READY
// ==========================

void pasar_a_ready(t_pcb* pcb) {

    pcb->estado = READY;

    pthread_mutex_lock(&mutex_ready);

    queue_push(cola_ready, pcb);

    pthread_mutex_unlock(&mutex_ready);

    printf("PID %d -> READY\n", pcb->pid);

    mostrar_colas();

    sem_post(&sem_ready);
}

// ==========================
// IO
// ==========================

void finalizar_io(t_pcb* pcb) {

    sacar_de_block(pcb);

    printf("[IO] Fin IO PID %d\n", pcb->pid);

    pasar_a_ready(pcb);
}
void* io_fake(void* arg) {

    t_pcb* pcb = (t_pcb*) arg;

    sleep(5);

    finalizar_io(pcb);

    return NULL;
}

// ==========================
// BLOCK
// ==========================

void pasar_a_block(t_pcb* pcb) {

    if(pcb->estado == BLOCK) {
        return;
    }

    pcb->estado = BLOCK;

    pthread_mutex_lock(&mutex_block);

    queue_push(cola_block, pcb);

    pthread_mutex_unlock(&mutex_block);

    pthread_t hilo_io;

    pthread_create(
        &hilo_io,
        NULL,
        io_fake,
        pcb
    );

    pthread_detach(hilo_io);

    printf("PID %d -> BLOCK\n", pcb->pid);

    mostrar_colas();
}

// ==========================
// EXIT
// ==========================

void pasar_a_exit(t_pcb* pcb) {

    pcb->estado = EXIT_STATE;

    pthread_mutex_lock(&mutex_exit);

    queue_push(cola_exit, pcb);

    pthread_mutex_unlock(&mutex_exit);

    printf("PID %d -> EXIT\n", pcb->pid);

    mostrar_colas();
}

// ==========================
// SACAR READY
// ==========================

t_pcb* sacar_de_ready() {

    pthread_mutex_lock(&mutex_ready);

    t_pcb* pcb = queue_pop(cola_ready);

    pthread_mutex_unlock(&mutex_ready);

    return pcb;
}

// ==========================
// LARGO PLAZO
// NEW -> READY
// ==========================

void* planificador_largo(void* arg) {

    while(1) {

        sem_wait(&sem_new);

        pthread_mutex_lock(&mutex_new);

        t_pcb* pcb = queue_pop(cola_new);

        pthread_mutex_unlock(&mutex_new);

        if(pcb != NULL) {

            printf("[LARGO PLAZO] ");

            pasar_a_ready(pcb);
        }
    }

    return NULL;
}

// ==========================
// RR TIMER
// ==========================

void* timer_quantum(void* arg) {

    t_pcb* pcb = (t_pcb*) arg;

    sleep(QUANTUM);

    if(pcb->estado == EXEC) {

        printf("Quantum vencido PID %d\n", pcb->pid);

        pasar_a_ready(pcb);

        sem_post(&sem_cpu_libre);
    }

    return NULL;
}

// ==========================
// CPU
// ==========================

void enviar_a_cpu(t_pcb* pcb) {

     pcb->estado = EXEC;
    printf("PID %d -> EXEC\n", pcb->pid);

    // Mandamos el PID a la CPU por socket
    uint32_t pid = (uint32_t) pcb->pid;
    send(fd_cpu, &pid, sizeof(uint32_t), 0);

    // Esperamos que la CPU nos devuelva el PID cuando termine
    uint32_t pid_terminado;
    recv(fd_cpu, &pid_terminado, sizeof(uint32_t), MSG_WAITALL);

    printf("CPU termino PID %d\n", pid_terminado);
    pasar_a_exit(pcb);
    sem_post(&sem_cpu_libre);
}

// ==========================
// CORTO PLAZO
// READY -> EXEC
// ==========================

void* planificador_corto(void* arg) {

    while(1) {

        sem_wait(&sem_ready);

        sem_wait(&sem_cpu_libre);

        t_pcb* pcb = sacar_de_ready();

        if(pcb != NULL) {

            printf("[CORTO PLAZO] ");

            enviar_a_cpu(pcb);
        }
    }

    return NULL;
}

// ==========================
// MUTEX
// ==========================

t_mutex_kernel* crear_mutex(char* nombre) {

    t_mutex_kernel* mutex = malloc(sizeof(t_mutex_kernel));

    mutex->nombre = nombre;

    mutex->owner = NULL;

    mutex->bloqueados = queue_create();

    return mutex;
}

// ==========================
// WAIT
// ==========================

void wait_mutex(t_mutex_kernel* mutex, t_pcb* pcb) {

    if(mutex->owner == NULL) {

        mutex->owner = pcb;

        printf(
            "PID %d toma mutex %s\n",
            pcb->pid,
            mutex->nombre
        );

    } else {

        printf(
            "PID %d bloqueado por mutex %s\n",
            pcb->pid,
            mutex->nombre
        );

        queue_push(mutex->bloqueados, pcb);

        pasar_a_block(pcb);

        sem_post(&sem_cpu_libre);
    }
}

// ==========================
// SIGNAL
// ==========================

void signal_mutex(t_mutex_kernel* mutex) {

    if(queue_is_empty(mutex->bloqueados)) {

        mutex->owner = NULL;

    } else {

        t_pcb* pcb = queue_pop(mutex->bloqueados);

        mutex->owner = pcb;

        printf(
            "PID %d desbloqueado mutex %s\n",
            pcb->pid,
            mutex->nombre
        );

        pasar_a_ready(pcb);
    }
}

void* atender_cliente_scheduler(void* arg) {

    int fd = *(int*)arg;
    free(arg);

    // Recibimos que modulo se conecto
    int32_t tipo_modulo;
    recv(fd, &tipo_modulo, sizeof(int32_t), MSG_WAITALL);

    // Respondemos OK
    int32_t ok = 0;
    send(fd, &ok, sizeof(int32_t), 0);

    switch(tipo_modulo) {
        case MODULO_CPU:
            fd_cpu = fd;
            printf("## CPU Conectada\n");
            break;
        case MODULO_IO:
            printf("## IO Conectado\n");
            break;
        default:
            printf("Modulo desconocido (%d)\n", tipo_modulo);
            break;
    }

    return NULL;
}

// Loop que acepta conexiones de CPUs e IOs
void* servidor_scheduler(void* arg) {
    while (1) {
        int* fd_cliente = malloc(sizeof(int));
        *fd_cliente = accept(fd_escucha, NULL, NULL);

        if (*fd_cliente == -1) {
            perror("accept");
            free(fd_cliente);
            continue;
        }

        pthread_t hilo;
        pthread_create(&hilo, NULL, atender_cliente_scheduler, fd_cliente);
        pthread_detach(hilo);
    }
    return NULL;
}

// ==========================
// MAIN
// ==========================

int main(int argc, char* argv[]) {

    saludar("kernel_scheduler");

    // ======================
    // INIT
    // ======================

    iniciar_colas();

    iniciar_mutexes();

    iniciar_semaforos();

    // ======================
    // SOCKET MEMORY
    // ======================

    fd_memory = creaConex(
        "127.0.0.1",
        "4444"
    );

    if(fd_memory != -1) {

        handC(
            fd_memory,
            MODULO_KERNELSCHEDULER
        );

        printf("Conectado a MEMORY\n");

    } else {

        printf("MEMORY no conectado\n");
    }

    // ======================
    // SERVER CPU / IO
    // ======================

    fd_escucha = inicServ("4445");
    pthread_t hilo_server;
    pthread_create(&hilo_server, NULL, servidor_scheduler, NULL);
    pthread_detach(hilo_server);

    printf("Servidor listo\n");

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

    // ======================
    // LOOP
    // ======================

    while(1) {

        sleep(1);
    }

    return 0;
}

