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
typedef struct {
    uint32_t pid;
    uint32_t motivo;
} t_cpu_return;
typedef struct {
    char opcode[20];
    char op1[20];
    char op2[20];
    char op3[20];
} t_instruccion;
typedef struct {
    uint32_t id;
    uint32_t base;
    uint32_t limite;
} t_segmento;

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
void* get_registro(t_cpu* cpu, char* nombre, size_t* size) {

    if (strcmp(nombre, "PC") == 0) {
        if (size) *size = sizeof(cpu->PC);
        return &cpu->PC;
    }

    if (strcmp(nombre, "AX") == 0) {
        if (size) *size = sizeof(cpu->AX);
        return &cpu->AX;
    }
    if (strcmp(nombre, "BX") == 0) {
        if (size) *size = sizeof(cpu->BX);
        return &cpu->BX;
    }
    if (strcmp(nombre, "CX") == 0) {
        if (size) *size = sizeof(cpu->CX);
        return &cpu->CX;
    }
    if (strcmp(nombre, "DX") == 0) {
        if (size) *size = sizeof(cpu->DX);
        return &cpu->DX;
    }

    if (strcmp(nombre, "EAX") == 0) {
        if (size) *size = sizeof(cpu->EAX);
        return &cpu->EAX;
    }
    if (strcmp(nombre, "EBX") == 0) {
        if (size) *size = sizeof(cpu->EBX);
        return &cpu->EBX;
    }
    if (strcmp(nombre, "ECX") == 0) {
        if (size) *size = sizeof(cpu->ECX);
        return &cpu->ECX;
    }
    if (strcmp(nombre, "EDX") == 0) {
        if (size) *size = sizeof(cpu->EDX);
        return &cpu->EDX;
    }

    if (strcmp(nombre, "SI") == 0) {
        if (size) *size = sizeof(cpu->SI);
        return &cpu->SI;
    }
    if (strcmp(nombre, "DI") == 0) {
        if (size) *size = sizeof(cpu->DI);
        return &cpu->DI;
    }

    if (size) *size = 0;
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

// ================= MMU =================

int traducir_direccion(uint32_t dir_logica, uint32_t tamanio,
                                    uint32_t tam_max_segmento, t_segmento* tabla,
                                    uint32_t cantidad, uint32_t* dir_fisica){
    
    uint32_t nro_segmento = dir_logica / tam_max_segmento;
    uint32_t desplazamiento = dir_logica % tam_max_segmento;

    for(uint32_t i=0;i<cantidad;i++){
        if(tabla[i].id == nro_segmento){

            if(desplazamiento + tamanio > tabla[i].limite){
                return -1; // SEG_FAULT
            }

            *dir_fisica = tabla[i].base + desplazamiento;
            return 0;
        }
    }

    return -1;
}
int check_interrupt(int fd_interrupt) {
    int flag;
    int r = recv(fd_interrupt, &flag, sizeof(int), MSG_DONTWAIT);

    if (r <= 0) return 0;

    return flag == 1;
}
int ejecutar(t_cpu* cpu, t_instruccion inst,
    int fd_memory_stick, t_segmento* tabla,
    uint32_t cantidad_segmentos, uint32_t tam_max_segmento) {
    
    if (strcmp(inst.opcode, "NOOP") == 0) {
        return 0;
    }

    if (strcmp(inst.opcode, "SET") == 0) {

    size_t size;
    void* reg = get_registro(cpu, inst.op1, &size);

    if (reg != NULL) {
        if (size == sizeof(uint8_t)) {
            *(uint8_t*)reg = (uint8_t)atoi(inst.op2);
        } else {
            *(uint32_t*)reg = (uint32_t)atoi(inst.op2);
        }
    }

    return 0;
}

    if (strcmp(inst.opcode, "SUM") == 0) {

    size_t s1, s2;
    void* r1 = get_registro(cpu, inst.op1, &s1);
    void* r2 = get_registro(cpu, inst.op2, &s2);

    if (r1 != NULL && r2 != NULL) {

        uint32_t v1 = (s1 == 1) ? *(uint8_t*)r1 : *(uint32_t*)r1;
        uint32_t v2 = (s2 == 1) ? *(uint8_t*)r2 : *(uint32_t*)r2;

        uint32_t res = v1 + v2;

        if (s1 == 1)
            *(uint8_t*)r1 = (uint8_t)res;
        else
            *(uint32_t*)r1 = res;
    }

    return 0;
}

    if (strcmp(inst.opcode, "SUB") == 0) {

    size_t s1, s2;
    void* r1 = get_registro(cpu, inst.op1, &s1);
    void* r2 = get_registro(cpu, inst.op2, &s2);

    if (r1 != NULL && r2 != NULL) {

        uint32_t v1 = (s1 == 1) ? *(uint8_t*)r1 : *(uint32_t*)r1;
        uint32_t v2 = (s2 == 1) ? *(uint8_t*)r2 : *(uint32_t*)r2;

        uint32_t res = v1 - v2;

        if (s1 == 1)
            *(uint8_t*)r1 = (uint8_t)res;
        else
            *(uint32_t*)r1 = res;
    }

    return 0;
}

    if (strcmp(inst.opcode, "JNZ") == 0) {
    size_t size;
    void* reg = get_registro(cpu, inst.op1, &size);

    if (reg != NULL) {
        uint32_t valor = 0;

        if (size == sizeof(uint8_t))
            valor = *(uint8_t*)reg;
        else
            valor = *(uint32_t*)reg;

        if (valor != 0) {
            cpu->PC = atoi(inst.op2);
            return 1;
        }
    }
    return 0;
}

    if (strcmp(inst.opcode, "WRITE_MEM") == 0) {

    uint32_t direccion_logica = atoi(inst.op1);
    uint32_t dir_fisica;

    if (traducir_direccion(
            direccion_logica,
            sizeof(uint32_t),
            tam_max_segmento,
            tabla,
            cantidad_segmentos,
            &dir_fisica) == -1) {
        return 99;
    }

    size_t size;
    void* reg = get_registro(cpu, inst.op2, &size);

    if (reg != NULL) {
        escribir_memoria(fd_memory_stick, dir_fisica, reg, size);
    }

    return 0;
}
    

    if (strcmp(inst.opcode, "READ_MEM") == 0) {

    uint32_t direccion_logica = atoi(inst.op1);
    uint32_t dir_fisica;

    if (traducir_direccion(
            direccion_logica,
            sizeof(uint32_t),
            tam_max_segmento,
            tabla,
            cantidad_segmentos,
            &dir_fisica) == -1) {
        return 99;
    }

    size_t size;
    void* reg = get_registro(cpu, inst.op2, &size);

    if (reg != NULL) {
        leer_memoria(fd_memory_stick, dir_fisica, reg, size);
    }

    return 0;
}

    
    if (reg != NULL) {
        leer_memoria(fd_memory_stick, dir_fisica, reg, sizeof(uint32_t));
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

    if(strcmp(inst.opcode,"MOV_IN")==0){

    uint32_t* reg_datos = get_registro(cpu,inst.op1);

    uint32_t dir_fisica;

    if(
        traducir_direccion(
            cpu->SI,
            sizeof(uint32_t),
            tam_max_segmento,
            tabla,
            cantidad_segmentos,
            &dir_fisica
        ) == -1
    ){
        return 99; // SEG_FAULT
    }

    leer_memoria(
        fd_memory_stick,
        dir_fisica,
        reg_datos,
        sizeof(uint32_t)
    );

    return 0;
}

    if(strcmp(inst.opcode,"MOV_OUT")==0){

    uint32_t* reg_datos = get_registro(cpu,inst.op1);

    uint32_t dir_fisica;

    if(
        traducir_direccion(
            cpu->DI,
            sizeof(uint32_t),
            tam_max_segmento,
            tabla,
            cantidad_segmentos,
            &dir_fisica
        ) == -1
    ){
        return 99;
    }

    escribir_memoria(
        fd_memory_stick,
        dir_fisica,
        reg_datos,
        sizeof(uint32_t)
    );

    return 0;
}

    if(strcmp(inst.opcode,"COPY_MEM")==0){

    uint32_t* reg_tam = get_registro(cpu,inst.op1);
    uint32_t tam = *reg_tam;

    uint32_t origen;
    uint32_t destino;

    if(traducir_direccion(cpu->SI, tam,
        tam_max_segmento, tabla,
        cantidad_segmentos, &origen) == -1)
        return 99;

    if(traducir_direccion(cpu->DI, tam,
        tam_max_segmento, tabla,
        cantidad_segmentos, &destino) == -1)
        return 99;

    void* buffer = malloc(tam);
    if(buffer == NULL) return 99;

    if(leer_memoria(fd_memory_stick, origen, buffer, tam) != 0){
        free(buffer);
        return 99;
    }

    if(escribir_memoria(fd_memory_stick, destino, buffer, tam) != 0){
        free(buffer);
        return 99;
    }

    free(buffer);
    return 0;
}

    if(strcmp(inst.opcode,"MEM_ALLOC")==0){
    return 3;
}

    if(strcmp(inst.opcode,"MEM_FREE")==0){
    return 4;
}

return 0;
}

void devolver_pid_al_scheduler(int fd_scheduler, uint32_t pid) {
    send(fd_scheduler, &pid, sizeof(uint32_t), 0);
}


int pedir_contexto(int fd_kernel_memory, uint32_t pid, t_cpu* cpu,
    t_segmento* tabla, uint32_t* cantidad, uint32_t* tam_max_segmento) {
    int32_t operacion = OP_OBTENER_CONTEXTO;
    send(fd_kernel_memory, &operacion, sizeof(int32_t), 0);
    send(fd_kernel_memory, &pid, sizeof(uint32_t), 0);

    int32_t estado;
    recv(fd_kernel_memory, &estado, sizeof(int32_t), MSG_WAITALL);
    if (estado != 0) return -1;

    // Registros
    recv(fd_kernel_memory, &cpu->PC,  sizeof(uint32_t), MSG_WAITALL);
    recv(fd_kernel_memory, &cpu->AX,  sizeof(uint8_t),  MSG_WAITALL);
    recv(fd_kernel_memory, &cpu->BX,  sizeof(uint8_t),  MSG_WAITALL);
    recv(fd_kernel_memory, &cpu->CX,  sizeof(uint8_t),  MSG_WAITALL);
    recv(fd_kernel_memory, &cpu->DX,  sizeof(uint8_t),  MSG_WAITALL);
    recv(fd_kernel_memory, &cpu->EAX, sizeof(uint32_t), MSG_WAITALL);
    recv(fd_kernel_memory, &cpu->EBX, sizeof(uint32_t), MSG_WAITALL);
    recv(fd_kernel_memory, &cpu->ECX, sizeof(uint32_t), MSG_WAITALL);
    recv(fd_kernel_memory, &cpu->EDX, sizeof(uint32_t), MSG_WAITALL);
    recv(fd_kernel_memory, &cpu->SI,  sizeof(uint32_t), MSG_WAITALL);
    recv(fd_kernel_memory, &cpu->DI,  sizeof(uint32_t), MSG_WAITALL);

    // Tabla de segmentos
    recv(fd_kernel_memory, cantidad, sizeof(uint32_t), MSG_WAITALL);
    for (uint32_t i = 0; i < *cantidad; i++) {
        recv(fd_kernel_memory, &tabla[i].id,     sizeof(uint32_t), MSG_WAITALL);
        recv(fd_kernel_memory, &tabla[i].base,   sizeof(uint32_t), MSG_WAITALL);
        recv(fd_kernel_memory, &tabla[i].limite, sizeof(uint32_t), MSG_WAITALL);
    }
    recv(fd_kernel_memory, tam_max_segmento, sizeof(uint32_t), MSG_WAITALL);
    return 0;
}

int guardar_contexto(
    int fd_kernel_memory,
    uint32_t pid,
    t_cpu* cpu,
    t_segmento* tabla,
    uint32_t cantidad) {
    int32_t operacion = OP_GUARDAR_CONTEXTO;
    send(fd_kernel_memory, &operacion, sizeof(int32_t), 0);
    send(fd_kernel_memory, &pid, sizeof(uint32_t), 0);

    // Registros
    send(fd_kernel_memory, &cpu->PC,  sizeof(uint32_t), 0);
    send(fd_kernel_memory, &cpu->AX,  sizeof(uint8_t),  0);
    send(fd_kernel_memory, &cpu->BX,  sizeof(uint8_t),  0);
    send(fd_kernel_memory, &cpu->CX,  sizeof(uint8_t),  0);
    send(fd_kernel_memory, &cpu->DX,  sizeof(uint8_t),  0);
    send(fd_kernel_memory, &cpu->EAX, sizeof(uint32_t), 0);
    send(fd_kernel_memory, &cpu->EBX, sizeof(uint32_t), 0);
    send(fd_kernel_memory, &cpu->ECX, sizeof(uint32_t), 0);
    send(fd_kernel_memory, &cpu->EDX, sizeof(uint32_t), 0);
    send(fd_kernel_memory, &cpu->SI,  sizeof(uint32_t), 0);
    send(fd_kernel_memory, &cpu->DI,  sizeof(uint32_t), 0);

    // Tabla de segmentos
    send(fd_kernel_memory, &cantidad, sizeof(uint32_t), 0);
    for (uint32_t i = 0; i < cantidad; i++) {
        send(fd_kernel_memory, &tabla[i].id,     sizeof(uint32_t), 0);
        send(fd_kernel_memory, &tabla[i].base,   sizeof(uint32_t), 0);
        send(fd_kernel_memory, &tabla[i].limite, sizeof(uint32_t), 0);
    }

    int32_t estado;
    recv(fd_kernel_memory, &estado, sizeof(int32_t), MSG_WAITALL);
    return estado;
}

void ciclo_cpu(
    int fd_scheduler,
    int fd_kernel_memory,
    int fd_memory_stick,
    uint32_t pid) {
    t_cpu cpu;
    memset(&cpu, 0, sizeof(t_cpu));

    t_segmento tabla_segmentos[64];
    uint32_t cantidad_segmentos = 0;
    uint32_t tam_max_segmento = 0;

    if (pedir_contexto(fd_kernel_memory, pid, &cpu, tabla_segmentos, &cantidad_segmentos, &tam_max_segmento) == -1) {
            printf("Error al obtener contexto del PID %u\n", pid);
            t_cpu_return ret;
ret.pid = pid;
ret.motivo = -2;
send(fd_scheduler, &ret, sizeof(ret), 0);
        return;
    }

    while (1) {
        
        char linea[MAX_LINE];
        memset(linea, 0, MAX_LINE);

        if (fetch_instruccion(fd_kernel_memory, pid, cpu.PC, linea) == -1) {
            printf("Error al obtener instruccion de Kernel Memory\n");
            guardar_contexto(fd_kernel_memory, pid, &cpu, tabla_segmentos, cantidad_segmentos);
            t_cpu_return ret;
ret.pid = pid;
ret.motivo = -3;

send(fd_scheduler, &ret, sizeof(ret), 0);
            break;
        }

        printf("FETCH PID %u PC %u: %s\n", pid, cpu.PC, linea);

        t_instruccion inst = decode(linea);
int resultado = ejecutar(
    &cpu,
    inst,
    fd_memory_stick,
    tabla_segmentos,
    cantidad_segmentos,
    tam_max_segmento
);

// ================= CHECK INTERRUPT =================
if (check_interrupt(fd_scheduler, pid)) {

   guardar_contexto(fd_kernel_memory, pid, &cpu, tabla_segmentos, cantidad_segmentos);

    t_cpu_return ret;
    ret.pid = pid;
    ret.motivo = -4; // interrupción

    send(fd_scheduler, &ret, sizeof(ret), 0);

    break;
}
        if (resultado == -1) {
            printf("Proceso %u finalizado\n", pid);
            guardar_contexto(fd_kernel_memory, pid, &cpu, tabla_segmentos, cantidad_segmentos);
            devolver_pid_al_scheduler(
                fd_scheduler,
                pid
            );

            break;
        }
        

        if (resultado == 2) {
            printf("Syscall %s - devuelvo proceso al Kernel Scheduler\n", inst.opcode);
            guardar_contexto(fd_kernel_memory, pid, &cpu, tabla_segmentos, cantidad_segmentos);
            devolver_pid_al_scheduler(
                fd_scheduler,
                pid
            );

            break;
        }
        if(resultado == 3){

        int32_t op = OP_CREAR_SEGMENTO;

        uint32_t id_segmento = atoi(inst.op1);
        uint32_t tamanio = atoi(inst.op2);

        send(fd_kernel_memory,&op,sizeof(int32_t),0);
        send(fd_kernel_memory,&pid,sizeof(uint32_t),0);
        send(fd_kernel_memory,&id_segmento,sizeof(uint32_t),0);
        send(fd_kernel_memory,&tamanio,sizeof(uint32_t),0);

        int32_t estado;
        recv(fd_kernel_memory,&estado,sizeof(int32_t),MSG_WAITALL);

    guardar_contexto(fd_kernel_memory, pid,
        &cpu, tabla_segmentos, cantidad_segmentos);
    devolver_pid_al_scheduler(fd_scheduler,pid);
    
    break;
    }

        if(resultado == 4){

          int32_t op = OP_ELIMINAR_SEGMENTO;

         uint32_t segmento = atoi(inst.op1);

         send(fd_kernel_memory,&op,sizeof(int32_t),0);
         send(fd_kernel_memory,&pid,sizeof(uint32_t),0);
         send(fd_kernel_memory,&segmento,sizeof(uint32_t),0);

         int32_t estado;
         recv(fd_kernel_memory,&estado,sizeof(int32_t),MSG_WAITALL);

         guardar_contexto( fd_kernel_memory, pid, &cpu,
                                     tabla_segmentos, cantidad_segmentos);

          devolver_pid_al_scheduler(fd_scheduler,pid);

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