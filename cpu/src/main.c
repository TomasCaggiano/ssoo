#include <utils/hello.h>
#include <utils/connect.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/socket.h>

#define PUERTO_KERNEL_MEMORY "4444"
#define PUERTO_SCHEDULER     "4446"
#define PUERTO_MEMORY_STICK  "4447"

#define MAX_LINE 128

typedef struct {
    uint32_t PC;

    uint32_t AX;
    uint32_t BX;
    uint32_t CX;
    uint32_t DX;

    uint32_t EAX;
    uint32_t EBX;
    uint32_t ECX;
    uint32_t EDX;

    uint32_t SI;
    uint32_t DI;
} t_cpu;

typedef struct {
    char opcode[20];
    char op1[20];
    char op2[20];
    char op3[20];
} t_instruccion;

t_instruccion decode(char* linea) {
    t_instruccion inst;
    memset(&inst, 0, sizeof(t_instruccion));

    sscanf(
        linea,
        "%s %s %s %s",
        inst.opcode,
        inst.op1,
        inst.op2,
        inst.op3
    );

    return inst;
}

uint32_t* get_registro(t_cpu* cpu, char* nombre) {
    if (strcmp(nombre, "PC") == 0) return &cpu->PC;

    if (strcmp(nombre, "AX") == 0) return &cpu->AX;
    if (strcmp(nombre, "BX") == 0) return &cpu->BX;
    if (strcmp(nombre, "CX") == 0) return &cpu->CX;
    if (strcmp(nombre, "DX") == 0) return &cpu->DX;

    if (strcmp(nombre, "EAX") == 0) return &cpu->EAX;
    if (strcmp(nombre, "EBX") == 0) return &cpu->EBX;
    if (strcmp(nombre, "ECX") == 0) return &cpu->ECX;
    if (strcmp(nombre, "EDX") == 0) return &cpu->EDX;

    if (strcmp(nombre, "SI") == 0) return &cpu->SI;
    if (strcmp(nombre, "DI") == 0) return &cpu->DI;

    return NULL;
}

int fetch_instruccion(
    int fd_kernel_memory,
    uint32_t pid,
    uint32_t pc,
    char* buffer
) {
    int32_t operacion = OP_FETCH;

    send(fd_kernel_memory, &operacion, sizeof(int32_t), 0);
    send(fd_kernel_memory, &pid, sizeof(uint32_t), 0);
    send(fd_kernel_memory, &pc, sizeof(uint32_t), 0);

    int recibidos = recv(
        fd_kernel_memory,
        buffer,
        MAX_LINE,
        MSG_WAITALL
    );

    if (recibidos <= 0) {
        return -1;
    }

    buffer[MAX_LINE - 1] = '\0';

    return 0;
}

int escribir_memoria(
    int fd_memory_stick,
    uint32_t direccion_fisica,
    void* datos,
    uint32_t tamanio
) {
    int32_t operacion = OP_ESCRIBIR_MEMORIA;
    int32_t estado;

    send(fd_memory_stick, &operacion, sizeof(int32_t), 0);
    send(fd_memory_stick, &direccion_fisica, sizeof(uint32_t), 0);
    send(fd_memory_stick, &tamanio, sizeof(uint32_t), 0);
    send(fd_memory_stick, datos, tamanio, 0);

    if (recv(fd_memory_stick, &estado, sizeof(int32_t), MSG_WAITALL) <= 0) {
        return -1;
    }

    return estado;
}

int leer_memoria(
    int fd_memory_stick,
    uint32_t direccion_fisica,
    void* destino,
    uint32_t tamanio
) {
    int32_t operacion = OP_LEER_MEMORIA;
    int32_t estado;

    send(fd_memory_stick, &operacion, sizeof(int32_t), 0);
    send(fd_memory_stick, &direccion_fisica, sizeof(uint32_t), 0);
    send(fd_memory_stick, &tamanio, sizeof(uint32_t), 0);

    if (recv(fd_memory_stick, &estado, sizeof(int32_t), MSG_WAITALL) <= 0) {
        return -1;
    }

    if (estado != 0) {
        return estado;
    }

    if (recv(fd_memory_stick, destino, tamanio, MSG_WAITALL) <= 0) {
        return -1;
    }

    return 0;
}

int ejecutar(
    t_cpu* cpu,
    t_instruccion inst,
    int fd_memory_stick
) {
    if (strcmp(inst.opcode, "NOOP") == 0) {
        return 0;
    }

    if (strcmp(inst.opcode, "SET") == 0) {
        uint32_t* reg = get_registro(cpu, inst.op1);

        if (reg != NULL) {
            *reg = atoi(inst.op2);
        }

        return 0;
    }

    if (strcmp(inst.opcode, "SUM") == 0) {
        uint32_t* r1 = get_registro(cpu, inst.op1);
        uint32_t* r2 = get_registro(cpu, inst.op2);

        if (r1 != NULL && r2 != NULL) {
            *r1 += *r2;
        }

        return 0;
    }

    if (strcmp(inst.opcode, "SUB") == 0) {
        uint32_t* r1 = get_registro(cpu, inst.op1);
        uint32_t* r2 = get_registro(cpu, inst.op2);

        if (r1 != NULL && r2 != NULL) {
            *r1 -= *r2;
        }

        return 0;
    }

    if (strcmp(inst.opcode, "JNZ") == 0) {
        uint32_t* reg = get_registro(cpu, inst.op1);

        if (reg != NULL && *reg != 0) {
            cpu->PC = atoi(inst.op2);
            return 1;
        }

        return 0;
    }

    if (strcmp(inst.opcode, "WRITE_MEM") == 0) {
        uint32_t direccion = atoi(inst.op1);
        uint32_t* reg = get_registro(cpu, inst.op2);

        if (reg != NULL) {
            escribir_memoria(
                fd_memory_stick,
                direccion,
                reg,
                sizeof(uint32_t)
            );
        }

        return 0;
    }

    if (strcmp(inst.opcode, "READ_MEM") == 0) {
        uint32_t direccion = atoi(inst.op1);
        uint32_t* reg = get_registro(cpu, inst.op2);

        if (reg != NULL) {
            leer_memoria(
                fd_memory_stick,
                direccion,
                reg,
                sizeof(uint32_t)
            );
        }

        return 0;
    }

    if (strcmp(inst.opcode, "STDOUT") == 0) {
        return 2;
    }

    if (strcmp(inst.opcode, "STDIN") == 0) {
        return 2;
    }

    if (strcmp(inst.opcode, "SLEEP") == 0) {
        return 2;
    }

    if (strcmp(inst.opcode, "EXIT") == 0) {
        return -1;
    }

    return 0;
}

void devolver_pid_al_scheduler(
    int fd_scheduler,
    uint32_t pid
) {
    send(
        fd_scheduler,
        &pid,
        sizeof(uint32_t),
        0
    );
}

void ciclo_cpu(
    int fd_scheduler,
    int fd_kernel_memory,
    int fd_memory_stick,
    uint32_t pid
) {
    t_cpu cpu;
    memset(&cpu, 0, sizeof(t_cpu));

    while (1) {
        char linea[MAX_LINE];
        memset(linea, 0, MAX_LINE);

        if (fetch_instruccion(fd_kernel_memory, pid, cpu.PC, linea) == -1) {
            printf("Error al obtener instruccion de Kernel Memory\n");
            devolver_pid_al_scheduler(fd_scheduler, pid);
            break;
        }

        printf("FETCH PID %u PC %u: %s\n", pid, cpu.PC, linea);

        t_instruccion inst = decode(linea);

        int resultado = ejecutar(
            &cpu,
            inst,
            fd_memory_stick
        );

        if (resultado == -1) {
            printf("Proceso %u finalizado\n", pid);

            devolver_pid_al_scheduler(
                fd_scheduler,
                pid
            );

            break;
        }

        if (resultado == 2) {
            printf("Syscall %s - devuelvo proceso al Kernel Scheduler\n", inst.opcode);

            devolver_pid_al_scheduler(
                fd_scheduler,
                pid
            );

            break;
        }

        if (resultado == 0) {
            cpu.PC++;
        }

        usleep(500000);
    }
}

int main(int argc, char* argv[]) {
    saludar("cpu");

    uint32_t id_cpu = 1;

    if (argc >= 2) {
        id_cpu = atoi(argv[1]);
    }

    int fd_scheduler = creaConex(
        "127.0.0.1",
        PUERTO_SCHEDULER
    );

    if (fd_scheduler == -1) {
        printf("No pude conectar Scheduler\n");
        return EXIT_FAILURE;
    }

    handC(
        fd_scheduler,
        MODULO_CPU
    );

    printf("CPU conectada a Scheduler\n");

    int fd_kernel_memory = creaConex(
        "127.0.0.1",
        PUERTO_KERNEL_MEMORY
    );

    if (fd_kernel_memory == -1) {
        printf("No pude conectar Kernel Memory\n");
        close(fd_scheduler);
        return EXIT_FAILURE;
    }

    handC(
        fd_kernel_memory,
        MODULO_CPU
    );

    printf("CPU conectada a Kernel Memory\n");

    int fd_memory_stick = creaConex(
        "127.0.0.1",
        PUERTO_MEMORY_STICK
    );

    if (fd_memory_stick == -1) {
        printf("No pude conectar Memory Stick\n");
        close(fd_scheduler);
        close(fd_kernel_memory);
        return EXIT_FAILURE;
    }

    handC(
        fd_memory_stick,
        MODULO_CPU
    );

    send(
        fd_memory_stick,
        &id_cpu,
        sizeof(uint32_t),
        0
    );

    printf("CPU %u conectada a Memory Stick\n", id_cpu);

    while (1) {
        uint32_t pid;

        printf("Esperando PID...\n");

        int recibidos = recv(
            fd_scheduler,
            &pid,
            sizeof(uint32_t),
            MSG_WAITALL
        );

        if (recibidos <= 0) {
            printf("Scheduler desconectado\n");
            break;
        }

        printf("Recibi PID: %u\n", pid);

        ciclo_cpu(
            fd_scheduler,
            fd_kernel_memory,
            fd_memory_stick,
            pid
        );
    }

    close(fd_scheduler);
    close(fd_kernel_memory);
    close(fd_memory_stick);

    return EXIT_SUCCESS;
}
