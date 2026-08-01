#include <utils/hello.h>
#include <utils/connect.h>
#include <commons/config.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <signal.h>
#include "protocolo_cpu.h"
#include <commons/log.h>
//#define IP_STICK "192.168.3.14" 
#define PUERTO_KERNEL_MEMORY "4444"
#define PUERTO_SCHEDULER     "4446"
#define MAX_LINE 128
#define MAX_SEGMENTOS 64
#define TAM_MAX_BUFFER_IO 1024
#define MAX_MEMORY_STICKS 16
t_log* logger;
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

typedef struct {
    int fd;
    uint32_t base;
    uint32_t tamanio;
    uint32_t puerto;
} t_stick_cpu;

uint32_t instruction_delay_us = 0;

t_stick_cpu sticks_cpu[MAX_MEMORY_STICKS];
uint32_t cantidad_sticks_cpu = 0;
// ===================== Estado global de interrupcion =====================
//
// El hilo que escucha el socket de interrupcion (fd_interrupt) corre en
// paralelo al hilo principal, que esta metido en el ciclo de ejecucion de
// instrucciones (ciclo_cpu). Necesitan comunicarse de forma segura: el
// hilo de interrupcion "marca" la bandera, el hilo principal la consulta
// entre instruccion e instruccion (nunca a mitad de una, para no dejar
// el contexto a medio guardar).
typedef struct {
    pthread_mutex_t mutex;
    int flag;          // 1 si llego una interrupcion pendiente
    uint32_t pid_objetivo;
} t_estado_interrupcion;

t_estado_interrupcion estado_interrupcion;
int conectar_stick_con_reintentos(char* ip, char* puerto_str, int intentos, int espera_ms);
void interrupcion_init(void) {
    pthread_mutex_init(&estado_interrupcion.mutex, NULL);
    estado_interrupcion.flag = 0;
    estado_interrupcion.pid_objetivo = 0;
}

// Hilo dedicado a escuchar el socket de interrupcion. Se queda bloqueado
// en recv() (no hace falta polling): cuando el Scheduler decide desalojar
// a esta CPU, manda un t_interrupcion y este hilo lo recibe y marca la
// bandera para que el hilo principal la vea en su proximo chequeo.
typedef struct {
    int fd_interrupt;
} t_arg_hilo_interrupt;

void* escuchar_interrupciones(void* arg) {
    t_arg_hilo_interrupt* a = (t_arg_hilo_interrupt*) arg;
    int fd_interrupt = a->fd_interrupt;
    free(a);

    while (1) {
        t_interrupcion msg;

        int recibidos = recv(
            fd_interrupt,
            &msg,
            sizeof(t_interrupcion),
            MSG_WAITALL
        );

        if (recibidos <= 0) {
            log_info(logger, "Se perdio la conexion del canal de interrupcion\n");
            break;
        }

        pthread_mutex_lock(&estado_interrupcion.mutex);
        estado_interrupcion.flag = 1;
        estado_interrupcion.pid_objetivo = msg.pid;
        pthread_mutex_unlock(&estado_interrupcion.mutex);

        log_info(logger, "## Interrupción recibida");
        log_info(logger,"##Interrupcion recibida para PID %u",msg.pid);
    }

    return NULL;
}

// Consultado por el ciclo de ejecucion entre instruccion e instruccion.
// Devuelve 1 (y limpia la bandera) solo si la interrupcion pendiente es
// para el pid que esta corriendo ahora mismo en esta CPU.
int hay_interrupcion_para(uint32_t pid) {
    int corresponde = 0;

    pthread_mutex_lock(&estado_interrupcion.mutex);

    if (estado_interrupcion.flag && estado_interrupcion.pid_objetivo == pid) {
        corresponde = 1;
        estado_interrupcion.flag = 0;
    }

    pthread_mutex_unlock(&estado_interrupcion.mutex);

    return corresponde;
}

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

//FUNCIONES DE MEMORY STICKS

t_stick_cpu* buscar_stick_cpu(uint32_t direccion_fisica) {
    for (uint32_t i = 0; i < cantidad_sticks_cpu; i++) {
        t_stick_cpu* stick = &sticks_cpu[i];

        if (
            direccion_fisica >= stick->base &&
            direccion_fisica < stick->base + stick->tamanio
        ) {
            return stick;
        }
    }

    return NULL;
}

int escribir_memoria_cpu(uint32_t direccion_fisica, void* datos, uint32_t tamanio) {
    uint32_t pendientes = tamanio;
    uint32_t direccion_actual = direccion_fisica;
    uint32_t offset = 0;

    while (pendientes > 0) {
        t_stick_cpu* stick = buscar_stick_cpu(direccion_actual);

        if (stick == NULL) {
            return -1;
        }

        uint32_t dir_local = direccion_actual - stick->base;
        uint32_t disponibles = stick->tamanio - dir_local;

        uint32_t cantidad =
            pendientes < disponibles ? pendientes : disponibles;

        int32_t operacion = OP_ESCRIBIR_MEMORIA;
        int32_t estado;

        send(stick->fd, &operacion, sizeof(int32_t), 0);
        send(stick->fd, &dir_local, sizeof(uint32_t), 0);
        send(stick->fd, &cantidad, sizeof(uint32_t), 0);
        send(stick->fd, (char*)datos + offset, cantidad, 0);

        recv(stick->fd, &estado, sizeof(int32_t), MSG_WAITALL);

        if (estado != 0) {
            return estado;
        }

         log_info(logger, "PID: %u - Accion: ESCRIBIR - Direccion Fisica: %u - Valor: %s",
         pid, direccion_actual, /* representación del valor escrito */);
        
        direccion_actual += cantidad;
        offset += cantidad;
        pendientes -= cantidad;
        
    }

    return 0;
}

int leer_memoria_cpu(uint32_t direccion_fisica, void* destino, uint32_t tamanio) {
    uint32_t pendientes = tamanio;
    uint32_t direccion_actual = direccion_fisica;
    uint32_t offset = 0;

    while (pendientes > 0) {
        t_stick_cpu* stick = buscar_stick_cpu(direccion_actual);

        if (stick == NULL) {
            return -1;
        }

        uint32_t dir_local = direccion_actual - stick->base;
        uint32_t disponibles = stick->tamanio - dir_local;

        uint32_t cantidad =
            pendientes < disponibles ? pendientes : disponibles;

        int32_t operacion = OP_LEER_MEMORIA;
        int32_t estado;

        send(stick->fd, &operacion, sizeof(int32_t), 0);
        send(stick->fd, &dir_local, sizeof(uint32_t), 0);
        send(stick->fd, &cantidad, sizeof(uint32_t), 0);

        recv(stick->fd, &estado, sizeof(int32_t), MSG_WAITALL);

        if (estado != 0) {
            return estado;
        }

        recv(
            stick->fd,
            (char*)destino + offset,
            cantidad,
            MSG_WAITALL
        );
        log_info(logger, "PID: %u - Accion: LEER - Direccion Fisica: %u - Valor: %s",
         pid, direccion_actual, /* representación del valor leído */);
        direccion_actual += cantidad;
        offset += cantidad;
        pendientes -= cantidad;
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

// Resultados posibles de ejecutar():
//   0  -> instruccion normal, avanzar PC
//   1  -> salto (PC ya fue modificado por la instruccion, no incrementar)
//   2  -> syscall de IO. Se completan los parametros de salida segun tipo:
//           - tipo_io_out: que IO es (STDIN/STDOUT/SLEEP)
//           - parametro_io_out: cantidad (STDIN) o milisegundos (SLEEP)
//           - tamanio_io_out / buffer_io_out: solo STDOUT (bytes leidos
//             de memoria, listos para mandarle al modulo IO)
//   3  -> MEM_ALLOC
//   4  -> MEM_FREE
//  -1  -> EXIT
//  99  -> SEG_FAULT (se trata como EXIT con error, ver ciclo_cpu)
int ejecutar(t_cpu* cpu, t_instruccion inst,
    int fd_memory_stick, t_segmento* tabla,
    uint32_t cantidad_segmentos, uint32_t tam_max_segmento,
    t_io_tipo* tipo_io_out, uint32_t* parametro_io_out,
    uint32_t* tamanio_io_out, char* buffer_io_out,
    uint32_t* direccion_fisica_out) {

    if (strcmp(inst.opcode, "NOOP") == 0) {
        return 0;
    }

    if (strcmp(inst.opcode, "SET") == 0) {

        size_t size;
        void* reg = get_registro(cpu, inst.op1, &size);

        if (reg != NULL) {
            if (size == sizeof(uint8_t)) {
                *(uint8_t*)reg = (uint8_t)atoi(inst.op2);
                log_info(logger, "CPU: despues de SET %s = %u\n",
                       inst.op1,
                       *(uint8_t*)reg);
            } else {
                *(uint32_t*)reg = (uint32_t)atoi(inst.op2);
            }
        }

        // El enunciado pide omitir el incremento automatico de PC si la
        // instruccion lo modifico. Reutilizamos el contrato de "salto"
        // (return 1) que ya usa JNZ: ciclo_cpu no incrementa PC cuando
        // ejecutar() devuelve 1.
        if (strcmp(inst.op1, "PC") == 0) {
            return 1;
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
        void* reg_datos = get_registro(cpu, inst.op2, &size);

        if (reg_datos != NULL) {
            escribir_memoria_cpu(dir_fisica, reg_datos, size);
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
            leer_memoria_cpu(dir_fisica, reg, size);
        }

        return 0;
    }

    if (strcmp(inst.opcode, "STDOUT") == 0) {
    if (tipo_io_out) *tipo_io_out = IO_TIPO_STDOUT;

    size_t s_dir, s_tam;
    void* reg_dir = get_registro(cpu, inst.op1, &s_dir);
    void* reg_tam = get_registro(cpu, inst.op2, &s_tam);
    if (reg_dir == NULL || reg_tam == NULL) return 0;

    uint32_t direccion_logica = (s_dir == 1) ? *(uint8_t*)reg_dir : *(uint32_t*)reg_dir;
    uint32_t tamanio          = (s_tam == 1) ? *(uint8_t*)reg_tam : *(uint32_t*)reg_tam;

    uint32_t dir_fisica;
    if (traducir_direccion(direccion_logica, tamanio, tam_max_segmento,
            tabla, cantidad_segmentos, &dir_fisica) == -1) {
        return 99;
    }

    if (buffer_io_out && tamanio <= TAM_MAX_BUFFER_IO) {
        if (leer_memoria_cpu(dir_fisica, buffer_io_out, tamanio) != 0) return 99;
    }

    if (parametro_io_out) *parametro_io_out = tamanio;
    if (tamanio_io_out) *tamanio_io_out = tamanio;
    return 2;
}

    if (strcmp(inst.opcode, "STDIN") == 0) {
    if (tipo_io_out) *tipo_io_out = IO_TIPO_STDIN;

    size_t s_dir, s_cant;
    void* reg_dir = get_registro(cpu, inst.op1, &s_dir);
    void* reg_cant = get_registro(cpu, inst.op2, &s_cant);
    if (reg_dir == NULL || reg_cant == NULL) return 0;

    uint32_t direccion_logica = (s_dir == 1) ? *(uint8_t*)reg_dir : *(uint32_t*)reg_dir;
    uint32_t cantidad = (s_cant == 1) ? *(uint8_t*)reg_cant : *(uint32_t*)reg_cant;

    uint32_t dir_fisica;
    if (traducir_direccion(direccion_logica, cantidad, tam_max_segmento,
            tabla, cantidad_segmentos, &dir_fisica) == -1) {
        return 99;
    }

    if (parametro_io_out) *parametro_io_out = cantidad;
    if (direccion_fisica_out) *direccion_fisica_out = dir_fisica;
    return 2;
}

    if (strcmp(inst.opcode, "SLEEP") == 0) {
        // Convencion: SLEEP <milisegundos>
        if (tipo_io_out) *tipo_io_out = IO_TIPO_SLEEP;
        if (parametro_io_out) *parametro_io_out = (uint32_t) atoi(inst.op1);
        return 2;
    }

    if (strcmp(inst.opcode, "EXIT") == 0) {
        return -1;
    }

    if(strcmp(inst.opcode,"MOV_IN")==0){

        size_t size_reg;
        void* reg_datos = get_registro(cpu, inst.op1, &size_reg);

        if (reg_datos == NULL) {
            return 0;
        }

        uint32_t dir_fisica;

        if(
            traducir_direccion(
                cpu->SI,
                (uint32_t)size_reg,
                tam_max_segmento,
                tabla,
                cantidad_segmentos,
                &dir_fisica
            ) == -1
        ){
            return 99;
        }

        leer_memoria_cpu(dir_fisica, reg_datos, size_reg);

        return 0;
    }

    if(strcmp(inst.opcode,"MOV_OUT")==0){

        size_t size_reg;
        void* reg_datos = get_registro(cpu, inst.op1, &size_reg);

        if (reg_datos == NULL) {
            return 0;
        }

        uint32_t dir_fisica;

        if(
            traducir_direccion(
                cpu->DI,
                (uint32_t)size_reg,
                tam_max_segmento,
                tabla,
                cantidad_segmentos,
                &dir_fisica
            ) == -1
        ){
            return 99;
        }

        escribir_memoria_cpu(dir_fisica, reg_datos, size_reg);

        return 0;
    }

    if(strcmp(inst.opcode,"COPY_MEM")==0){

        size_t size_reg;
        void* reg_tam = get_registro(cpu, inst.op1, &size_reg);

        if (reg_tam == NULL) {
            return 0;
        }

        uint32_t tam = (size_reg == sizeof(uint8_t))
            ? *(uint8_t*)reg_tam
            : *(uint32_t*)reg_tam;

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

        if(leer_memoria_cpu(origen, buffer, tam) != 0){
            free(buffer);
            return 99;
        }

        if(escribir_memoria_cpu(destino, buffer, tam) != 0){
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

    if (strcmp(inst.opcode, "MUTEX_CREATE") == 0) {
        return 5;
    }

    if (strcmp(inst.opcode, "MUTEX_LOCK") == 0) {
        return 6;
    }

    if (strcmp(inst.opcode, "MUTEX_UNLOCK") == 0) {
        return 7;
    }

    if (strcmp(inst.opcode, "INIT_PROC") == 0) {
        return 8;
    }

    return 0;
}

// Unico punto de salida hacia el Scheduler: SIEMPRE manda un t_cpu_return
// completo, sin excepciones. Esto reemplaza tanto al viejo
// devolver_pid_al_scheduler() (que mandaba solo un uint32_t) como a los
// sends sueltos de t_cpu_return en los casos de error: todos confluyen aca.
void retornar_al_scheduler(int fd_scheduler, uint32_t pid, t_motivo_retorno motivo) {
    t_cpu_return ret;
    ret.pid = pid;
    ret.motivo = (uint32_t) motivo;

    send(fd_scheduler, &ret, sizeof(t_cpu_return), 0);
}

int pedir_contexto(int fd_kernel_memory, uint32_t pid, t_cpu* cpu,
    t_segmento* tabla, uint32_t* cantidad, uint32_t* tam_max_segmento) {
    int32_t operacion = OP_OBTENER_CONTEXTO;
    send(fd_kernel_memory, &operacion, sizeof(int32_t), 0);
    send(fd_kernel_memory, &pid, sizeof(uint32_t), 0);
    
    int32_t estado;
    recv(fd_kernel_memory, &estado, sizeof(int32_t), MSG_WAITALL);
    if (estado != 0) return -1;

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

    recv(fd_kernel_memory, cantidad, sizeof(uint32_t), MSG_WAITALL);

    if (*cantidad > MAX_SEGMENTOS) {
        log_info(logger, 
            "ERROR: Kernel Memory informo %u segmentos, "
            "supera el maximo soportado (%d). Truncando.\n",
            *cantidad, MAX_SEGMENTOS
        );
        *cantidad = MAX_SEGMENTOS;
    }

    for (uint32_t i = 0; i < *cantidad; i++) {
        recv(fd_kernel_memory, &tabla[i].id,     sizeof(uint32_t), MSG_WAITALL);
        recv(fd_kernel_memory, &tabla[i].base,   sizeof(uint32_t), MSG_WAITALL);
        recv(fd_kernel_memory, &tabla[i].limite, sizeof(uint32_t), MSG_WAITALL);
    }
    recv(fd_kernel_memory, tam_max_segmento, sizeof(uint32_t), MSG_WAITALL);
    recv(fd_kernel_memory, &instruction_delay_us, sizeof(uint32_t), MSG_WAITALL);

    return 0;
}

int guardar_contexto(
    int fd_kernel_memory,
    uint32_t pid,
    t_cpu* cpu,
    t_segmento* tabla,
    uint32_t cantidad) {
    int32_t operacion = OP_GUARDAR_CONTEXTO;
    log_info(logger, "CPU recibe AX=%u\n", cpu->AX);
    log_info(logger, "CPU: OP_GUARDAR_CONTEXTO = %d\n", OP_GUARDAR_CONTEXTO);
    log_info(logger, "CPU: enviando operacion = %d\n", operacion);

    send(fd_kernel_memory, &operacion, sizeof(int32_t), 0);
    send(fd_kernel_memory, &pid, sizeof(uint32_t), 0);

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

// Limpia cualquier interrupcion pendiente, sin importar a que pid
// correspondia. Se llama al arrancar el ciclo de un proceso nuevo, para
// evitar el siguiente escenario de carrera:
//   1) El Scheduler decide expropiar al PID X (proceso lento en mandar
//      la interrupcion, por la latencia normal de red/scheduling).
//   2) Antes de que la interrupcion llegue, el proceso X ya termino por
//      su cuenta (EXIT) y la CPU paso a ejecutar otro PID.
//   3) Si mas adelante esa MISMA CPU vuelve a recibir el PID X (por
//      ejemplo, X volvio de un BLOCK por IO), la interrupcion vieja
//      seguiria marcada con pid_objetivo == X y seria consumida por
//      error en el primer chequeo del nuevo ciclo, matando al proceso
//      por una interrupcion que ya no correspondia a nada.
// Limpiar el flag al arrancar cada ciclo elimina esta ventana: cualquier
// interrupcion recibida ANTES de que el proceso actual empiece a correr
// se descarta, porque por definicion ya no puede ser una orden valida
// para este PID (el Scheduler solo interrumpe procesos que estan
// EXEC en este momento, y recien ahora este PID está pasando a EXEC).
void limpiar_interrupciones_pendientes(void) {
    pthread_mutex_lock(&estado_interrupcion.mutex);
    estado_interrupcion.flag = 0;
    pthread_mutex_unlock(&estado_interrupcion.mutex);
}

void ciclo_cpu(int fd_scheduler, int fd_kernel_memory, int fd_memory_stick, uint32_t pid) {

    t_cpu cpu;
    memset(&cpu, 0, sizeof(t_cpu));

    limpiar_interrupciones_pendientes();

    t_segmento tabla_segmentos[MAX_SEGMENTOS];
    uint32_t cantidad_segmentos = 0;
    uint32_t tam_max_segmento = 0;

    if (pedir_contexto(fd_kernel_memory, pid, &cpu, tabla_segmentos, &cantidad_segmentos, &tam_max_segmento) == -1) {
        log_info(logger, "Error al obtener contexto del PID %u\n", pid);
        retornar_al_scheduler(fd_scheduler, pid, MOTIVO_ERROR_CONTEXTO);

        log_info(logger, "CPU: recibe -> PID=%u AX=%u PC=%u\n",
       pid, cpu.AX, cpu.PC);
        return;
    }

    while (1) {

        // Chequeo de interrupcion ANTES de cada fetch: si llego mientras
        // este proceso esperaba en la cola de READY o entre instrucciones,
        // la atendemos ya mismo, sin ni siquiera buscar la proxima
        // instruccion.
        if (hay_interrupcion_para(pid)) {
            log_info(logger,"PID %u desalojado por interrupcion",pid);
            
            guardar_contexto(fd_kernel_memory, pid, &cpu, tabla_segmentos, cantidad_segmentos);
            retornar_al_scheduler(fd_scheduler, pid, MOTIVO_INTERRUPTED);
            return;
        }

        char linea[MAX_LINE];
        memset(linea, 0, MAX_LINE);

        if (fetch_instruccion(fd_kernel_memory, pid, cpu.PC, linea) == -1) {
            log_info(logger, "Error al obtener instruccion de Kernel Memory\n");
            
            guardar_contexto(fd_kernel_memory, pid, &cpu, tabla_segmentos, cantidad_segmentos);
            retornar_al_scheduler(fd_scheduler, pid, MOTIVO_ERROR_FETCH);
            return;
        }

        log_info(logger, "## PID: %u - FETCH - Program Counter: %u", pid, cpu.PC);

        t_instruccion inst = decode(linea);
        log_info(logger,
    "## PID: %u - Ejecutando: %s - %s %s %s",
    pid,
    inst.opcode,
    inst.op1,
    inst.op2,
    inst.op3
);
        t_io_tipo tipo_io = IO_TIPO_STDOUT; // default, solo se usa si resultado == 2
        uint32_t parametro_io = 0;
        uint32_t tamanio_io = 0;
        char buffer_io[TAM_MAX_BUFFER_IO];
        uint32_t direccion_fisica_stdin = 0;
        int resultado = ejecutar(&cpu, inst, fd_memory_stick, tabla_segmentos, cantidad_segmentos,tam_max_segmento,
            &tipo_io, &parametro_io, &tamanio_io, buffer_io, &direccion_fisica_stdin);

        if (resultado == -1) {
            log_info(logger,"PID %u finalizado normalmente",pid);
            
                log_info(logger,"## PID: %u - Registros finales: "
        "AX=%u BX=%u CX=%u DX=%u "
        "EAX=%u EBX=%u ECX=%u EDX=%u "
        "SI=%u DI=%u PC=%u",
        pid,
        cpu.AX, cpu.BX, cpu.CX, cpu.DX,
        cpu.EAX, cpu.EBX, cpu.ECX, cpu.EDX,
        cpu.SI, cpu.DI, cpu.PC
    );

            // Mandar OP_FINALIZAR_PROCESO al Kernel Memory
            int32_t op = OP_FINALIZAR_PROCESO;
            send(fd_kernel_memory, &op, sizeof(int32_t), 0);
            send(fd_kernel_memory, &pid, sizeof(uint32_t), 0);
            
            int32_t estado;
            recv(fd_kernel_memory, &estado, sizeof(int32_t), MSG_WAITALL);
            
            retornar_al_scheduler(fd_scheduler, pid, MOTIVO_EXIT);
            break;
        }

        if (resultado == 99) {
            // SEG_FAULT: se trata como fin anormal del proceso.
            log_error(logger,"PID %u finalizado por SEGMENTATION FAULT",pid);
            log_info(logger, "CPU: Guardando contexto PID=%u PC=%u\n", pid, cpu.PC);
            
            guardar_contexto(fd_kernel_memory, pid, &cpu, tabla_segmentos, cantidad_segmentos);
            retornar_al_scheduler(fd_scheduler, pid, MOTIVO_SEG_FAULT);
            return;
        }

        if (resultado == 2) {
             cpu.PC++;
            log_info(logger,"PID %u ejecuta %s y pasa a BLOCK",pid,inst.opcode);
            log_info(logger, "CPU: Guardando contexto PID=%u PC=%u\n", pid, cpu.PC);
           
            guardar_contexto(fd_kernel_memory, pid, &cpu, tabla_segmentos, cantidad_segmentos);

            // El motivo BLOCK_IO va acompanado de un t_solicitud_io con
            // todo lo que el Scheduler necesita para reenviarle el pedido
            // al modulo IO correspondiente (ver protocolo_cpu.h). Para
            // STDOUT, ademas, se manda el buffer de datos leido de
            // memoria a continuacion del struct.
            t_cpu_return ret;
            ret.pid = pid;
            ret.motivo = (uint32_t) MOTIVO_BLOCK_IO;
            send(fd_scheduler, &ret, sizeof(t_cpu_return), 0);
        t_solicitud_io solicitud;
        solicitud.tipo = (uint32_t) tipo_io;
        solicitud.parametro_numerico = parametro_io;
        solicitud.tamanio_datos = (tipo_io == IO_TIPO_STDOUT) ? tamanio_io : 0;
        solicitud.direccion_fisica = (tipo_io == IO_TIPO_STDIN) ? direccion_fisica_stdin : 0;
        send(fd_scheduler, &solicitud, sizeof(t_solicitud_io), 0);
            if (tipo_io == IO_TIPO_STDOUT && tamanio_io > 0) {
                send(fd_scheduler, buffer_io, tamanio_io, 0);
            }

            return;
        }

        if (resultado == 3) {
    cpu.PC++;

    int32_t op = OP_CREAR_SEGMENTO;
    uint32_t id_segmento = atoi(inst.op1);
    uint32_t tamanio = atoi(inst.op2);

    send(fd_kernel_memory, &op, sizeof(int32_t), 0);
    send(fd_kernel_memory, &pid, sizeof(uint32_t), 0);
    send(fd_kernel_memory, &id_segmento, sizeof(uint32_t), 0);
    send(fd_kernel_memory, &tamanio, sizeof(uint32_t), 0);

    int32_t estado;
    recv(fd_kernel_memory, &estado, sizeof(int32_t), MSG_WAITALL);

    log_info(logger,"MEM_ALLOC estado=%d",estado);

    if (estado == 0)
    {
        recv(fd_kernel_memory, &tabla_segmentos[cantidad_segmentos].id, sizeof(uint32_t), MSG_WAITALL);
        recv(fd_kernel_memory, &tabla_segmentos[cantidad_segmentos].base, sizeof(uint32_t), MSG_WAITALL);
        recv(fd_kernel_memory, &tabla_segmentos[cantidad_segmentos].limite, sizeof(uint32_t), MSG_WAITALL);

        cantidad_segmentos++;

        log_info(logger,
            "Nuevo segmento id=%u base=%u limite=%u",
            tabla_segmentos[cantidad_segmentos-1].id,
            tabla_segmentos[cantidad_segmentos-1].base,
            tabla_segmentos[cantidad_segmentos-1].limite
        );
    }

    log_info(logger, "CPU: Guardando contexto PID=%u PC=%u\n", pid, cpu.PC);

    guardar_contexto(fd_kernel_memory, pid, &cpu, tabla_segmentos, cantidad_segmentos);
    retornar_al_scheduler(fd_scheduler, pid, MOTIVO_MEM_ALLOC);
    return;
}
 
        if (resultado == 4) {
            cpu.PC++;
            int32_t op = OP_ELIMINAR_SEGMENTO;

            uint32_t segmento = atoi(inst.op1);

            send(fd_kernel_memory, &op, sizeof(int32_t), 0);
            send(fd_kernel_memory, &pid, sizeof(uint32_t), 0);
            send(fd_kernel_memory, &segmento, sizeof(uint32_t), 0);

            int32_t estado;
            recv(fd_kernel_memory, &estado, sizeof(int32_t), MSG_WAITALL);
            log_info(logger, "CPU: Guardando contexto PID=%u PC=%u\n", pid, cpu.PC);

            for (uint32_t i = 0; i < cantidad_segmentos; i++)
            {
                if (tabla_segmentos[i].id == segmento)
                {
                    for (uint32_t j = i; j < cantidad_segmentos - 1; j++)
                        tabla_segmentos[j] = tabla_segmentos[j + 1];

                    cantidad_segmentos--;
                    break;
                }
            }
            
            guardar_contexto(fd_kernel_memory, pid, &cpu, tabla_segmentos, cantidad_segmentos);
            retornar_al_scheduler(fd_scheduler, pid, MOTIVO_MEM_FREE);
            return;
        }

        if (resultado == 5) {
            // MUTEX_CREATE: el Scheduler crea el mutex y devuelve ok.
            // El proceso NO se bloquea, sigue ejecutando.
            cpu.PC++;
            guardar_contexto(fd_kernel_memory, pid, &cpu,
                             tabla_segmentos, cantidad_segmentos);

            t_cpu_return ret = { .pid = pid,
                                 .motivo = MOTIVO_MUTEX_CREATE };
            send(fd_scheduler, &ret, sizeof(t_cpu_return), 0);

            t_solicitud_mutex sol;
            memset(&sol, 0, sizeof(sol));
            strncpy(sol.nombre, inst.op1, sizeof(sol.nombre) - 1);
            send(fd_scheduler, &sol, sizeof(t_solicitud_mutex), 0);

            // El Scheduler responde ok=0 y devuelve el PID para seguir.
            int32_t ok;
            recv(fd_scheduler, &ok, sizeof(int32_t), MSG_WAITALL);

            uint32_t nuevo_pid;
            recv(fd_scheduler, &nuevo_pid, sizeof(uint32_t), MSG_WAITALL);
            pid = nuevo_pid;

            // Recargar contexto del proceso que el Scheduler nos asignó.
            memset(&cpu, 0, sizeof(t_cpu));
            cantidad_segmentos = 0;
            tam_max_segmento = 0;
            limpiar_interrupciones_pendientes();

            if (pedir_contexto(fd_kernel_memory, pid, &cpu,
                               tabla_segmentos, &cantidad_segmentos,
                               &tam_max_segmento) == -1) {
                retornar_al_scheduler(fd_scheduler, pid,
                                      MOTIVO_ERROR_CONTEXTO);
                return;
            }
            continue;
        }

        if (resultado == 6) {
            // MUTEX_LOCK: el Scheduler decide si el proceso sigue (mutex
            // libre) o se bloquea (mutex ocupado).
            cpu.PC++;
            
            guardar_contexto(fd_kernel_memory, pid, &cpu,
                             tabla_segmentos, cantidad_segmentos);

            t_cpu_return ret = { .pid = pid,
                                 .motivo = MOTIVO_MUTEX_LOCK };
            send(fd_scheduler, &ret, sizeof(t_cpu_return), 0);

            t_solicitud_mutex sol;
            memset(&sol, 0, sizeof(sol));
            strncpy(sol.nombre, inst.op1, sizeof(sol.nombre) - 1);
            send(fd_scheduler, &sol, sizeof(t_solicitud_mutex), 0);

            // Respuesta del Scheduler:
            //   ok = 0 → mutex libre, el mismo proceso continúa
            //   ok = 1 → mutex ocupado, el proceso se bloqueó;
            //             el Scheduler nos manda otro PID a ejecutar
            int32_t bloqueado;
            recv(fd_scheduler, &bloqueado, sizeof(int32_t), MSG_WAITALL);

            uint32_t nuevo_pid;
            recv(fd_scheduler, &nuevo_pid, sizeof(uint32_t), MSG_WAITALL);
            pid = nuevo_pid;

            memset(&cpu, 0, sizeof(t_cpu));
            cantidad_segmentos = 0;
            tam_max_segmento = 0;
            limpiar_interrupciones_pendientes();

            if (pedir_contexto(fd_kernel_memory, pid, &cpu,
                               tabla_segmentos, &cantidad_segmentos,
                               &tam_max_segmento) == -1) {
                retornar_al_scheduler(fd_scheduler, pid,
                                      MOTIVO_ERROR_CONTEXTO);
                return;
            }
            continue;
        }

        if (resultado == 7) {
            // MUTEX_UNLOCK: el Scheduler libera el mutex, posiblemente
            // desbloquea un proceso en espera (con herencia de prioridad
            // resuelta del lado Scheduler), y devuelve el PID a ejecutar.
            cpu.PC++;
            
            guardar_contexto(fd_kernel_memory, pid, &cpu,
                             tabla_segmentos, cantidad_segmentos);

            t_cpu_return ret = { .pid = pid,
                                 .motivo = MOTIVO_MUTEX_UNLOCK };
            send(fd_scheduler, &ret, sizeof(t_cpu_return), 0);

            t_solicitud_mutex sol;
            memset(&sol, 0, sizeof(sol));
            strncpy(sol.nombre, inst.op1, sizeof(sol.nombre) - 1);
            send(fd_scheduler, &sol, sizeof(t_solicitud_mutex), 0);

            int32_t ok;
            recv(fd_scheduler, &ok, sizeof(int32_t), MSG_WAITALL);

            uint32_t nuevo_pid;
            recv(fd_scheduler, &nuevo_pid, sizeof(uint32_t), MSG_WAITALL);
            pid = nuevo_pid;

            memset(&cpu, 0, sizeof(t_cpu));
            cantidad_segmentos = 0;
            tam_max_segmento = 0;
            limpiar_interrupciones_pendientes();

            if (pedir_contexto(fd_kernel_memory, pid, &cpu,
                               tabla_segmentos, &cantidad_segmentos,
                               &tam_max_segmento) == -1) {
                retornar_al_scheduler(fd_scheduler, pid,
                                      MOTIVO_ERROR_CONTEXTO);
                return;
            }
            continue;
        }

        if (resultado == 8) {
            cpu.PC++;
            
            guardar_contexto(fd_kernel_memory, pid, &cpu,
                             tabla_segmentos, cantidad_segmentos);

            t_cpu_return ret = { .pid = pid, .motivo = MOTIVO_INIT_PROC };
            send(fd_scheduler, &ret, sizeof(t_cpu_return), 0);

            t_solicitud_init_proc sol;
            memset(&sol, 0, sizeof(sol));
            strncpy(sol.path, inst.op1, sizeof(sol.path) - 1);
            sol.prioridad = atoi(inst.op2);
            send(fd_scheduler, &sol, sizeof(t_solicitud_init_proc), 0);

            int32_t ok;
            recv(fd_scheduler, &ok, sizeof(int32_t), MSG_WAITALL);

            uint32_t nuevo_pid;
            recv(fd_scheduler, &nuevo_pid, sizeof(uint32_t), MSG_WAITALL);

            if (nuevo_pid == pid) {
                // El mismo proceso sigue — solo recargar contexto
                // (el PC ya fue incrementado antes de guardar)
                if (pedir_contexto(fd_kernel_memory, pid, &cpu,
                                   tabla_segmentos, &cantidad_segmentos,
                                   &tam_max_segmento) == -1) {
                    retornar_al_scheduler(fd_scheduler, pid,
                                         MOTIVO_ERROR_CONTEXTO);
                    return;
                }
                limpiar_interrupciones_pendientes();
                continue;
            } else {
                // El Scheduler nos cambió de proceso (caso raro pero posible)
                pid = nuevo_pid;
                memset(&cpu, 0, sizeof(t_cpu));
                cantidad_segmentos = 0;
                tam_max_segmento = 0;
                limpiar_interrupciones_pendientes();
                if (pedir_contexto(fd_kernel_memory, pid, &cpu,
                                   tabla_segmentos, &cantidad_segmentos,
                                   &tam_max_segmento) == -1) {
                    retornar_al_scheduler(fd_scheduler, pid,
                                         MOTIVO_ERROR_CONTEXTO);
                    return;
                }
                continue;
            }
        }
        
        if (resultado == 0) {
            cpu.PC++;
        }
        // resultado == 1 (salto): PC ya fue seteado por la instruccion JNZ.

        if (instruction_delay_us > 0)
            usleep(instruction_delay_us);
    }
}

int obtener_memory_sticks(
    int fd_kernel_memory,
    uint32_t id_cpu
) {
    int32_t operacion = OP_OBTENER_MEMORY_STICKS;

    send(fd_kernel_memory, &operacion, sizeof(int32_t), 0);

    recv(
        fd_kernel_memory,
        &cantidad_sticks_cpu,
        sizeof(uint32_t),
        MSG_WAITALL
    );

    if (cantidad_sticks_cpu > MAX_MEMORY_STICKS) {
        cantidad_sticks_cpu = MAX_MEMORY_STICKS;
    }

    for (uint32_t i = 0; i < cantidad_sticks_cpu; i++) {
        recv(fd_kernel_memory, &sticks_cpu[i].base, sizeof(uint32_t), MSG_WAITALL);
        recv(fd_kernel_memory, &sticks_cpu[i].tamanio, sizeof(uint32_t), MSG_WAITALL);
        recv(fd_kernel_memory, &sticks_cpu[i].puerto, sizeof(uint32_t), MSG_WAITALL);

        char puerto_str[16];
        sprintf(puerto_str, "%u", sticks_cpu[i].puerto);

        sticks_cpu[i].fd = conectar_stick_con_reintentos(IP_STICK, puerto_str, 10, 100); // hasta 1s

        if (sticks_cpu[i].fd == -1) {
            log_info(logger, "No pude conectar Memory Stick puerto %u\n", sticks_cpu[i].puerto);
            return -1;
        }

        handC(sticks_cpu[i].fd, MODULO_CPU);

        send(sticks_cpu[i].fd, &id_cpu, sizeof(uint32_t), 0);

        log_info(
    logger,
    "Memory Stick conectado - Puerto:%u Base:%u Tamaño:%u",
    sticks_cpu[i].puerto,
    sticks_cpu[i].base,
    sticks_cpu[i].tamanio
);
    }

    return 0;
}

int conectar_stick_con_reintentos(char* ip, char* puerto_str, int intentos, int espera_ms) {
    for (int i = 0; i < intentos; i++) {
        int fd = creaConex(ip, puerto_str);
        if (fd != -1) {
            return fd;
        }
        usleep(espera_ms * 1000);
    }
    return -1;
}

int main(int argc, char* argv[]) {
    signal(SIGPIPE, SIG_IGN);
    saludar("cpu");
    if (argc < 3) {
        log_info(logger, "Uso: %s [Archivo Config] [Identificador]\n", argv[0]);
        return EXIT_FAILURE;
    }
    t_config *config = config_create(argv[1]);
    if (config == NULL) {
        log_info(logger, "No pude abrir %s\n", argv[1]);
        return EXIT_FAILURE;
    }

char *log_level = config_get_string_value(config, "LOG_LEVEL");
logger = log_create(
    "cpu.log",
    "CPU",
    true,
    log_level_from_string(log_level)
);

if(logger == NULL){
    printf("No se pudo crear el logger\n");
    config_destroy(config);
    return EXIT_FAILURE;
}

log_info(logger, "CPU iniciada");
log_info(logger, "LOG_LEVEL = %s\n", log_level);

    interrupcion_init();

    uint32_t id_cpu = 1;

    if (argc >= 2) {
        id_cpu = atoi(argv[2]);
    }

    int fd_scheduler = creaConex(
        IP_SCHEDULER,
        PUERTO_SCHEDULER
    );

    if (fd_scheduler == -1) {
        log_error(logger, "No pude conectar Scheduler");
        return EXIT_FAILURE;
    }

    handC(
        fd_scheduler,
        MODULO_CPU
    );
    send(fd_scheduler, &id_cpu, sizeof(uint32_t), 0);
    log_info(logger, "Conectado a Scheduler");

    int fd_kernel_memory = creaConex(
        IP_MEMORY,
        PUERTO_KERNEL_MEMORY
    );

    if (fd_kernel_memory == -1) {
        log_error(logger, "No pude conectar Kernel Memory");
        close(fd_scheduler);
        return EXIT_FAILURE;
    }

    handC(
        fd_kernel_memory,
        MODULO_CPU
    );

    log_info(logger, "Conectado a Kernel Memory");

    if (obtener_memory_sticks(fd_kernel_memory, id_cpu) == -1) {
    log_info(logger, "No pude obtener/conectar Memory Sticks\n");
    close(fd_scheduler);
    close(fd_kernel_memory);
    config_destroy(config);
    return EXIT_FAILURE;
}

    
    // Conexion al canal de interrupcion: socket dedicado y separado de
    // fd_scheduler. El Scheduler es servidor en PUERTO_INTERRUPT, asi que
    // esto debe conectarse DESPUES de que el Scheduler ya este escuchando
    // ahi (igual orden de arranque que para los demas modulos).
    int fd_interrupt = creaConex(
        IP_SCHEDULER,
        PUERTO_INTERRUPT
    );

   if (fd_interrupt == -1) {
        log_info(logger, "No pude conectar canal de interrupcion\n");
        close(fd_scheduler);
        close(fd_kernel_memory);
        for (uint32_t i = 0; i < cantidad_sticks_cpu; i++) close(sticks_cpu[i].fd);
        return EXIT_FAILURE;
    }

    // Le avisamos al Scheduler que id de CPU tiene este canal de
    // interrupcion, para que sepa por cual de las conexiones de
    // interrupcion mandar el desalojo cuando corresponda a esta CPU.
    send(fd_interrupt, &id_cpu, sizeof(uint32_t), 0);

    log_info(logger, "CPU %u conectada a canal de interrupcion\n", id_cpu);

    t_arg_hilo_interrupt* arg_hilo = malloc(sizeof(t_arg_hilo_interrupt));
    arg_hilo->fd_interrupt = fd_interrupt;

    pthread_t hilo_interrupt;
    pthread_create(&hilo_interrupt, NULL, escuchar_interrupciones, arg_hilo);
    pthread_detach(hilo_interrupt);

    while (1) {
        uint32_t pid;

        log_info(logger, "Esperando PID");

        int recibidos = recv(
            fd_scheduler,
            &pid,
            sizeof(uint32_t),
            MSG_WAITALL
        );

        if (recibidos <= 0) {
            log_info(logger, "Scheduler desconectado\n");
            break;
        }

        log_info(logger, "Recibido PID %u", pid);

        ciclo_cpu(
            fd_scheduler,
            fd_kernel_memory,
            sticks_cpu[0].fd,
            pid
        );
    }

    close(fd_scheduler);
    close(fd_kernel_memory);
    for (uint32_t i = 0; i < cantidad_sticks_cpu; i++) close(sticks_cpu[i].fd);
    close(fd_interrupt);

    config_destroy(config);
log_destroy(logger);

return EXIT_SUCCESS;
}
