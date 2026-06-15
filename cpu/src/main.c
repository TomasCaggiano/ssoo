#include <utils/hello.h>
#include <utils/connect.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>

// ================= CPU =================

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

// ================= INSTRUCCION =================

typedef struct {

    char opcode[20];
    char op1[20];
    char op2[20];

} t_instruccion;

// ================= INSTRUCCIONES =================

char* instrucciones[] = {

    "SET AX 5",
    "SET BX 3",
    "SUM AX BX",
    "SUB AX BX",
    "STDOUT AX",
    "EXIT"
};

int cantidad_instrucciones = 6;

// ================= PARSER =================

t_instruccion decode(char* linea) {

    t_instruccion inst = {0};

    sscanf(
        linea,
        "%s %s %s",
        inst.opcode,
        inst.op1,
        inst.op2
    );

    return inst;
}

// ================= REGISTROS =================

uint32_t* get_registro(
    t_cpu* cpu,
    char* nombre
) {

    if(strcmp(nombre, "AX") == 0)
        return &cpu->AX;

    if(strcmp(nombre, "BX") == 0)
        return &cpu->BX;

    if(strcmp(nombre, "CX") == 0)
        return &cpu->CX;

    if(strcmp(nombre, "DX") == 0)
        return &cpu->DX;

    if(strcmp(nombre, "EAX") == 0)
        return &cpu->EAX;

    if(strcmp(nombre, "EBX") == 0)
        return &cpu->EBX;

    if(strcmp(nombre, "ECX") == 0)
        return &cpu->ECX;

    if(strcmp(nombre, "EDX") == 0)
        return &cpu->EDX;

    if(strcmp(nombre, "PC") == 0)
        return &cpu->PC;

    return NULL;
}

// ================= FETCH =================

char* fetch(uint32_t pc) {

    if(pc >= cantidad_instrucciones) {

        return "EXIT";
    }

    return instrucciones[pc];
}

// ================= EXECUTE =================

int ejecutar(
    t_cpu* cpu,
    t_instruccion inst
) {

    if(strcmp(inst.opcode, "NOOP") == 0) {

        return 0;
    }

    if(strcmp(inst.opcode, "SET") == 0) {

        uint32_t* reg =
            get_registro(cpu, inst.op1);

        if(reg != NULL) {

            *reg = atoi(inst.op2);
        }

        return 0;
    }

    if(strcmp(inst.opcode, "SUM") == 0) {

        uint32_t* r1 =
            get_registro(cpu, inst.op1);

        uint32_t* r2 =
            get_registro(cpu, inst.op2);

        if(r1 != NULL && r2 != NULL) {

            *r1 += *r2;
        }

        return 0;
    }

    if(strcmp(inst.opcode, "SUB") == 0) {

        uint32_t* r1 =
            get_registro(cpu, inst.op1);

        uint32_t* r2 =
            get_registro(cpu, inst.op2);

        if(r1 != NULL && r2 != NULL) {

            *r1 -= *r2;
        }

        return 0;
    }

    if(strcmp(inst.opcode, "JNZ") == 0) {

        uint32_t* reg =
            get_registro(cpu, inst.op1);

        if(reg != NULL && *reg != 0) {

            cpu->PC = atoi(inst.op2);

            return 1;
        }

        return 0;
    }

    if(strcmp(inst.opcode, "EXIT") == 0) {

        return -1;
    }

    if(
        strcmp(inst.opcode, "STDOUT") == 0 ||
        strcmp(inst.opcode, "STDIN") == 0 ||
        strcmp(inst.opcode, "SLEEP") == 0
    ) {

        return 2;
    }

    return 0;
}

// ================= CICLO CPU =================

void ciclo_cpu(
    int fd_scheduler,
    uint32_t pid
) {

    t_cpu cpu = {0};

    cpu.PC = 0;

    while(1) {

        char* linea =
            fetch(cpu.PC);

        printf(
            "FETCH: %s\n",
            linea
        );

        t_instruccion inst =
            decode(linea);

        int res =
            ejecutar(&cpu, inst);

        if(res == -1) {

            printf(
                "Proceso %d finalizado\n",
                pid
            );

            send(
                fd_scheduler,
                &pid,
                sizeof(uint32_t),
                0
            );

            break;
        }

        if(res == 2) {

            printf(
                "Syscall -> devuelvo al Kernel\n"
            );

            send(
                fd_scheduler,
                &pid,
                sizeof(uint32_t),
                0
            );

            break;
        }

        if(res == 0) {

            cpu.PC++;
        }

        usleep(500000);
    }
}

// ================= MAIN =================

int main(int argc, char* argv[]) {

    saludar("cpu");

    int fd_scheduler =
        creaConex(
            "127.0.0.1",
            "4446"
        );
    int fd_memory_stick = creaConex("127.0.0.1", "4447");
    handC(fd_memory_stick, MODULO_CPU);
    uint32_t id_cpu = 1;
    send(fd_memory_stick, &id_cpu, sizeof(uint32_t), 0);
    
    if(fd_scheduler == -1) {

        printf(
            "No pude conectar Scheduler\n"
        );

        return EXIT_FAILURE;
    }

    handC(
        fd_scheduler,
        MODULO_CPU
    );

    printf(
        "CPU conectada a Scheduler\n"
    );

    while(1) {

        uint32_t pid;

        printf(
            "Esperando PID...\n"
        );

        if(
            recv(
                fd_scheduler,
                &pid,
                sizeof(uint32_t),
                MSG_WAITALL
            ) <= 0
        ) {

            break;
        }

        printf(
            "Recibi PID: %d\n",
            pid
        );

        ciclo_cpu(
            fd_scheduler,
            pid
        );
    }

    return 0;
}