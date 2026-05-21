#include <utils/hello.h>
#include <utils/connect.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>

#define MAX_LINE 128

// ================= CPU =================

typedef struct {
    uint32_t PC;

    uint8_t AX;
    uint8_t BX;
    uint8_t CX;
    uint8_t DX;

    uint32_t EAX;
    uint32_t EBX;
    uint32_t ECX;
    uint32_t EDX;

    uint32_t SI;
    uint32_t DI;

} t_cpu;

// ================= INSTRUCCION =================

typedef struct {
    char opcode[20];
    char op1[20];
    char op2[20];
} t_instruccion;

// ================= PARSER =================

t_instruccion decode(char* linea) {
    t_instruccion inst = {0};
    sscanf(linea, "%s %s %s", inst.opcode, inst.op1, inst.op2);
    return inst;
}

// ================= REGISTROS =================

uint32_t* get_registro(t_cpu* cpu, char* nombre) {

    if (strcmp(nombre, "AX") == 0) return (uint32_t*)&cpu->AX;
    if (strcmp(nombre, "BX") == 0) return (uint32_t*)&cpu->BX;
    if (strcmp(nombre, "CX") == 0) return (uint32_t*)&cpu->CX;
    if (strcmp(nombre, "DX") == 0) return (uint32_t*)&cpu->DX;

    if (strcmp(nombre, "EAX") == 0) return &cpu->EAX;
    if (strcmp(nombre, "EBX") == 0) return &cpu->EBX;
    if (strcmp(nombre, "ECX") == 0) return &cpu->ECX;
    if (strcmp(nombre, "EDX") == 0) return &cpu->EDX;

    if (strcmp(nombre, "PC") == 0) return &cpu->PC;

    return NULL;
}

// ================= FETCH (desde Memory) =================

char* fetch(int fd_memory, uint32_t pid, uint32_t pc) {

    // Avisamos a Kernel Memory que este mensaje es un pedido de instruccion
    int32_t operacion = OP_FETCH;
    send(fd_memory, &operacion, sizeof(int32_t), 0);

    // Mandamos el PID y el PC como antes
    send(fd_memory, &pid, sizeof(uint32_t), 0);
    send(fd_memory, &pc, sizeof(uint32_t), 0);

    static char buffer[MAX_LINE];
    memset(buffer, 0, MAX_LINE);
    recv(fd_memory, buffer, MAX_LINE, MSG_WAITALL);

    return buffer;
}

// ================= EXECUTE =================

int ejecutar(t_cpu* cpu, t_instruccion inst) {

    if (strcmp(inst.opcode, "NOOP") == 0) return 0;

    if (strcmp(inst.opcode, "SET") == 0) {
        uint32_t* reg = get_registro(cpu, inst.op1);
        *reg = atoi(inst.op2);
        return 0;
    }

    if (strcmp(inst.opcode, "SUM") == 0) {
        uint32_t* r1 = get_registro(cpu, inst.op1);
        uint32_t* r2 = get_registro(cpu, inst.op2);
        *r1 += *r2;
        return 0;
    }

    if (strcmp(inst.opcode, "SUB") == 0) {
        uint32_t* r1 = get_registro(cpu, inst.op1);
        uint32_t* r2 = get_registro(cpu, inst.op2);
        *r1 -= *r2;
        return 0;
    }

    if (strcmp(inst.opcode, "JNZ") == 0) {
        uint32_t* reg = get_registro(cpu, inst.op1);

        if (*reg != 0) {
            cpu->PC = atoi(inst.op2);
            return 1; // PC modificado
        }
        return 0;
    }

    if (strcmp(inst.opcode, "EXIT") == 0) {
        return -1;
    }

    // Syscall → devolvemos control al Kernel
    if (strncmp(inst.opcode, "MUTEX", 5) == 0 ||
        strncmp(inst.opcode, "MEM_", 4) == 0 ||
        strcmp(inst.opcode, "SLEEP") == 0 ||
        strcmp(inst.opcode, "STDOUT") == 0 ||
        strcmp(inst.opcode, "STDIN") == 0) {

        return 2; // syscall
    }

    return 0;
}

// ================= CICLO CPU =================

void ciclo_cpu(int fd_memory, int fd_scheduler, uint32_t pid) {

    t_cpu cpu = {0};
    cpu.PC = 0;

    int running = 1;

    while (running) {

        // FETCH
        char* linea = fetch(fd_memory, pid, cpu.PC);

        printf("FETCH: %s\n", linea);

        // DECODE
        t_instruccion inst = decode(linea);

        // EXECUTE
        int res = ejecutar(&cpu, inst);

        if (res == -1) {
            printf("Proceso %d finalizado\n", pid);
            send(fd_scheduler, &pid, sizeof(uint32_t), 0);
            break;
        }

        if (res == 2) {
            printf("Syscall → devuelvo al Kernel\n");
            send(fd_scheduler, &pid, sizeof(uint32_t), 0);
            break;
        }

        // UPDATE PC
        if (res == 0) {
            cpu.PC++;
        }

        // CHECK INTERRUPT (simulado)
        // Podrías usar recv no bloqueante
    }
}

// ================= MAIN =================

int main(int argc, char* argv[]) {

    saludar("cpu");

    int fd_stick = creaConex("127.0.0.1","4446");
    int fd_scheduler = creaConex("127.0.0.1", "4445");
    int fd_memory = creaConex("127.0.0.1", "4444");

    printf("Preparo la manito\n");

    handC(fd_stick, MODULO_CPU);
    handC(fd_scheduler, MODULO_CPU);
    handC(fd_memory, MODULO_CPU);

    while (1) {

        uint32_t pid;

        printf("Esperando PID...\n");

        if (recv(fd_scheduler, &pid, sizeof(uint32_t), MSG_WAITALL) <= 0) {
            break;
        }

        printf("Recibí PID: %d\n", pid);

        ciclo_cpu(fd_memory, fd_scheduler, pid);
    }

    return 0;
}