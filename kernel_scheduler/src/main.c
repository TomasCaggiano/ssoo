#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <semaphore.h>
#include <unistd.h>

#include <commons/collections/queue.h>

#include <utils/connect.h>
#include <utils/hello.h>

#define FIFO 0
#define RR 1

#define QUANTUM 3000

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
// IO
// ==========================

typedef enum {
    IO_STDIN_OP,
    IO_STDOUT_OP,
    IO_SLEEP_OP
} op_code;

// ==========================
// PCB
// ==========================

typedef struct {

    int pid;

    t_estado estado;

    int quantum;

} t_pcb;

// ==========================
// COLAS
// ==========================

t_queue* cola_new;
t_queue* cola_ready;
t_queue* cola_block;
t_queue* cola_exit;

// ==========================
// MUTEXES
// ==========================

pthread_mutex_t mutex_new;
pthread_mutex_t mutex_ready;
pthread_mutex_t mutex_block;
pthread_mutex_t mutex_exit;

pthread_mutex_t mutex_io_send;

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
int fd_escucha;
int fd_io_stdin;
int fd_io_stdout;
int fd_io_sleep;

// ==========================
// CONFIG
// ==========================

int algoritmo = RR;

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

    pthread_mutex_init(&mutex_io_send, NULL);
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

    printf(
        "NEW: %d | READY: %d | BLOCK: %d | EXIT: %d\n",
        queue_size(cola_new),
        queue_size(cola_ready),
        queue_size(cola_block),
        queue_size(cola_exit)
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
    pcb->quantum = QUANTUM;

    printf("PCB %d creado\n", pid);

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
// SACAR BLOCK
// ==========================

t_pcb* sacar_de_block_por_pid(int pid) {

    pthread_mutex_lock(&mutex_block);

    t_queue* aux = queue_create();

    t_pcb* encontrado = NULL;

    while(!queue_is_empty(cola_block)) {

        t_pcb* pcb = queue_pop(cola_block);

        if(pcb->pid == pid) {

            encontrado = pcb;

        } else {

            queue_push(aux, pcb);
        }
    }

    while(!queue_is_empty(aux)) {

        queue_push(
            cola_block,
            queue_pop(aux)
        );
    }

    queue_destroy(aux);

    pthread_mutex_unlock(&mutex_block);

    return encontrado;
}

// ==========================
// BLOCK
// ==========================

void pasar_a_block(t_pcb* pcb) {

    pcb->estado = BLOCK;

    pthread_mutex_lock(&mutex_block);

    queue_push(cola_block, pcb);

    pthread_mutex_unlock(&mutex_block);

    printf("PID %d -> BLOCK\n", pcb->pid);

    mostrar_colas();
}

// ==========================
// IO SEND
// ==========================

void pedir_io_sleep(t_pcb* pcb, int tiempo_ms) {

    op_code codigo = IO_SLEEP_OP;

    pthread_mutex_lock(&mutex_io_send);

    send(
        fd_io_sleep,
        &codigo,
        sizeof(op_code),
        0
    );

    send(
        fd_io_sleep,
        &pcb->pid,
        sizeof(int),
        0
    );

    send(
        fd_io_sleep,
        &tiempo_ms,
        sizeof(int),
        0
    );

    int pid;
    int ok;

    recv(
        fd_io_sleep,
        &pid,
        sizeof(int),
        MSG_WAITALL
    );

    recv(
        fd_io_sleep,
        &ok,
        sizeof(int),
        MSG_WAITALL
    );

    pthread_mutex_unlock(&mutex_io_send);

    t_pcb* desbloqueado =
        sacar_de_block_por_pid(pid);

    if(desbloqueado != NULL) {

        printf(
            "[IO SLEEP] PID %d desbloqueado\n",
            desbloqueado->pid
        );

        pasar_a_ready(desbloqueado);
    }
}
void pedir_io_stdout(t_pcb* pcb, char* texto) {

    op_code codigo = IO_STDOUT_OP;

    int size = strlen(texto);

    pthread_mutex_lock(&mutex_io_send);

    send(
        fd_io_stdout,
        &codigo,
        sizeof(op_code),
        0
    );

    send(
        fd_io_stdout,
        &pcb->pid,
        sizeof(int),
        0
    );

    send(
        fd_io_stdout,
        &size,
        sizeof(int),
        0
    );

    send(
        fd_io_stdout,
        texto,
        size,
        0
    );

    int pid;
    int ok;

    recv(
        fd_io_stdout,
        &pid,
        sizeof(int),
        MSG_WAITALL
    );

    recv(
        fd_io_stdout,
        &ok,
        sizeof(int),
        MSG_WAITALL
    );

    pthread_mutex_unlock(&mutex_io_send);

    t_pcb* desbloqueado =
        sacar_de_block_por_pid(pid);

    if(desbloqueado != NULL) {

        printf(
            "[IO STDOUT] PID %d desbloqueado\n",
            desbloqueado->pid
        );

        pasar_a_ready(desbloqueado);
    }
}
void pedir_io_stdin(t_pcb* pcb, int cantidad) {

    op_code codigo = IO_STDIN_OP;

    pthread_mutex_lock(&mutex_io_send);

    send(
        fd_io_stdin,
        &codigo,
        sizeof(op_code),
        0
    );

    send(
        fd_io_stdin,
        &pcb->pid,
        sizeof(int),
        0
    );

    send(
        fd_io_stdin,
        &cantidad,
        sizeof(int),
        0
    );

    int pid;
    int ok;

    recv(
        fd_io_stdin,
        &pid,
        sizeof(int),
        MSG_WAITALL
    );

    recv(
        fd_io_stdin,
        &ok,
        sizeof(int),
        MSG_WAITALL
    );

    pthread_mutex_unlock(&mutex_io_send);

    t_pcb* desbloqueado =
        sacar_de_block_por_pid(pid);

    if(desbloqueado != NULL) {

        printf(
            "[IO STDIN] PID %d desbloqueado\n",
            desbloqueado->pid
        );

        pasar_a_ready(desbloqueado);
    }
}
// ==========================
// IO RECV
// ==========================
/*
void* atender_respuestas_io(void* arg) {

    while(1) {

        int pid;
        int resultado;

        recv(
            fd_io,
            &pid,
            sizeof(int),
            MSG_WAITALL
        );

        recv(
            fd_io,
            &resultado,
            sizeof(int),
            MSG_WAITALL
        );

        t_pcb* pcb = sacar_de_block_por_pid(pid);

        if(pcb != NULL) {

            printf(
                "[IO] PID %d desbloqueado\n",
                pcb->pid
            );

            pasar_a_ready(pcb);
        }
    }

    return NULL;
}
*/
// ==========================
// ESPERAR IO
// ==========================

void esperar_io() {

    printf("Esperando IO STDIN...\n");

    fd_io_stdin = accept(
        fd_escucha,
        NULL,
        NULL
    );

    printf("STDIN conectado\n");

    int32_t handshake;

    recv(
        fd_io_stdin,
        &handshake,
        sizeof(int32_t),
        MSG_WAITALL
    );

    int32_t ok = 0;

    send(
        fd_io_stdin,
        &ok,
        sizeof(int32_t),
        0
    );

    // =========================

    printf("Esperando IO STDOUT...\n");

    fd_io_stdout = accept(
        fd_escucha,
        NULL,
        NULL
    );

    printf("STDOUT conectado\n");

    recv(
        fd_io_stdout,
        &handshake,
        sizeof(int32_t),
        MSG_WAITALL
    );

    send(
        fd_io_stdout,
        &ok,
        sizeof(int32_t),
        0
    );

    // =========================

    printf("Esperando IO SLEEP...\n");

    fd_io_sleep = accept(
        fd_escucha,
        NULL,
        NULL
    );

    printf("SLEEP conectado\n");

    recv(
        fd_io_sleep,
        &handshake,
        sizeof(int32_t),
        MSG_WAITALL
    );

    send(
        fd_io_sleep,
        &ok,
        sizeof(int32_t),
        0
    );

    printf("Todos los IO conectados\n");
}

// ==========================
// LARGO PLAZO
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
// TIMER RR
// ==========================

void* timer_quantum(void* arg) {

    t_pcb* pcb = (t_pcb*) arg;

    usleep(QUANTUM * 1000);

    if(pcb->estado != EXEC) {

        return NULL;
    }

    printf(
        "Quantum vencido PID %d\n",
        pcb->pid
    );

    pasar_a_ready(pcb);

    sem_post(&sem_cpu_libre);

    return NULL;
}
// ==========================
// CPU
// ==========================
void enviar_a_cpu(t_pcb* pcb) {

    pcb->estado = EXEC;

    printf("PID %d -> EXEC\n", pcb->pid);

    // ======================
    // RR
    // ======================

    if(algoritmo == RR) {

        pthread_t hilo_quantum;

        pthread_create(
            &hilo_quantum,
            NULL,
            timer_quantum,
            pcb
        );

        pthread_detach(hilo_quantum);
    }

    // ======================
    // CPU FAKE
    // ======================

    sleep(2);

    int resultado = rand() % 3;

    switch(resultado) {

        // ==================
        // EXIT
        // ==================

        case 0:

    pcb->estado = EXIT_STATE;

    pasar_a_exit(pcb);

    sem_post(&sem_cpu_libre);

    break;

        // ==================
        // BLOCK + IO
        // ==================

        case 1:

    pcb->estado = BLOCK;

    pasar_a_block(pcb);

    sem_post(&sem_cpu_libre);

    {
        int tipo_io = rand() % 3;

        switch(tipo_io) {

            case 0:

                printf(
                    "[KERNEL] PID %d pide IO SLEEP\n",
                    pcb->pid
                );

                pedir_io_sleep(
                    pcb,
                    3000
                );

                break;

            case 1:

                printf(
                    "[KERNEL] PID %d pide IO STDOUT\n",
                    pcb->pid
                );

                pedir_io_stdout(
                    pcb,
                    "Hola desde Scheduler"
                );

                break;

            case 2:

                printf(
                    "[KERNEL] PID %d pide IO STDIN\n",
                    pcb->pid
                );

                pedir_io_stdin(
                    pcb,
                    20
                );

                break;
        }
    }

    break;

        // ==================
        // FIFO
        // ==================

        case 2:

    if(algoritmo == FIFO) {

        pcb->estado = EXIT_STATE;

        pasar_a_exit(pcb);

        sem_post(&sem_cpu_libre);

    } else {

        pcb->estado = READY;

        pasar_a_ready(pcb);

        sem_post(&sem_cpu_libre);
    }

    break;
    }
}

// ==========================
// CORTO PLAZO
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
// MAIN
// ==========================

int main(int argc, char* argv[]) {

    saludar("kernel_scheduler");

    iniciar_colas();

    iniciar_mutexes();

    iniciar_semaforos();

    // ======================
    // MEMORY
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
    // SERVER IO
    // ======================

    fd_escucha = inicServ("4445");

    printf("Servidor listo\n");

    esperar_io();

    // ======================
    // HILO RECV IO
    // ======================
/*
    pthread_t hilo_io_recv;

    pthread_create(
        &hilo_io_recv,
        NULL,
        atender_respuestas_io,
        NULL
    );

    pthread_detach(hilo_io_recv);
*/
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