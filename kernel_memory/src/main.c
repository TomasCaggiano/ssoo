#include <utils/hello.h>
#include <utils/connect.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include <commons/collections/list.h>

#define MAX_LINE     128
#define MAX_PROCESOS 64

// ============================================================
// Tabla PID → archivo de instrucciones (hardcodeado por ahora)
// ============================================================

// Guardamos el PID y el path del archivo
typedef struct {
    uint32_t pid; // Numero que identifica a cada proceso
    char* path; // Direccion de donde esta el archivo en disco 
} t_entrada_tabla;


// Creamos el struct con el PID y el path
void tabla_agregar(uint32_t pid, char* path) {
    t_entrada_tabla* entrada = malloc(sizeof(t_entrada_tabla));
    entrada->pid = pid;
    entrada->path = strdup(path);
    list_add(tabla_procesos, entrada);
}

static uint32_t pid_buscado;

bool mismo_pid(void* elemento) {
    t_entrada_tabla* entrada = (t_entrada_tabla*) elemento;
    return entrada->pid == pid_buscado;
}

char* tabla_buscar(uint32_t pid) {
    pid_buscado = pid;
    t_entrada_tabla* entrada = list_find(tabla_procesos, mismo_pid);
    if (entrada == NULL) return NULL;
    return entrada->path;
}

/* 
Dado el path de un archivo de instrucciones y un numero de linea (PC),
lee el archivo linea por linea hasta llegar a la linea que corresponde
al PC (Program Counter) y la guarda en el buffer. Si el PC esta fuera de rango devuelve "EXIT" 
*/

int obtener_instruccion(const char* path, uint32_t pc, char* buffer) {
    FILE* archivo = fopen(path, "r");
    if (archivo == NULL) {
        printf("Error abriendo archivo: %s\n", path);
        return -1;
    }

    char linea[MAX_LINE];
    uint32_t linea_actual = 0;

    while (fgets(linea, MAX_LINE, archivo)) {
        linea[strcspn(linea, "\n")] = '\0'; // strcspn es una función de C que busca la primera 
        //ocurrencia de un caracter dentro de un string y te devuelve la posición donde lo encontró
        if (linea_actual == pc) {
            strncpy(buffer, linea, MAX_LINE);
            fclose(archivo);
            return 0;
        }
        linea_actual++;
    }

    fclose(archivo);
    // Si el PC está fuera de rango devolvemos EXIT
    strncpy(buffer, "EXIT", MAX_LINE);
    return 0;
}

// El Kernel Memory tiene que recibir el PID y el PC, y mandar la instrucción.

/*Atiende a una CPU conectada. Primero hace el handshake,
y despues entra en un loop recibiendo PID y PC,
buscando la instruccion correspondiente y devolviendosela a la CPU. */

void* atender_cliente(void* arg) {
    int fd = *(int*)arg; // fd es "file descriptor" 
    free(arg);

    // Handshake
    int32_t tipo_modulo;
    recv(fd, &tipo_modulo, sizeof(int32_t), MSG_WAITALL); // recv es la función para recibir datos por un socket

    if (tipo_modulo == MODULO_CPU) {
        printf("## CPU Conectada - FD: %d\n", fd);
    } else if (tipo_modulo == MODULO_KERNELSCHEDULER) {
        printf("## Kernel Scheduler Conectado - FD del socket: %d\n", fd);
    }

    int32_t ok = 0;
    send(fd, &ok, sizeof(int32_t), 0);

    // Loop de atencion de pedidos
    while (1) {
        uint32_t pid, pc;

        // Recibir PID
        int r = recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);
        if (r <= 0) break; // cliente desconectado

        // Recibir PC
        recv(fd, &pc, sizeof(uint32_t), MSG_WAITALL);

        // Buscar el archivo del PID
        char* path = tabla_buscar(pid);
        char respuesta[MAX_LINE];
        memset(respuesta, 0, MAX_LINE);

        if (path == NULL) {
            strncpy(respuesta, "EXIT", MAX_LINE);
        } else {
            obtener_instruccion(path, pc, respuesta);
        }

        printf("## PID: %u - Obtener instrucción: %u - Instrucción: %s\n", pid, pc, respuesta);

        send(fd, respuesta, MAX_LINE, 0);
    }

    close(fd);
    return NULL;
}


int main(int argc, char* argv[]) {
    int main(int argc, char* argv[]) {
    saludar("kernel_memory");

    // Creamos la lista de procesos
    tabla_procesos = list_create();

    // Hardcodeamos los procesos por ahora
    // Cuando el Scheduler mande la creacion de proceso, esto se reemplaza
    tabla_agregar(0, "proceso0.psc");
    tabla_agregar(1, "proceso1.psc");
    tabla_agregar(2, "proceso2.psc");

    // Iniciamos el servidor en el puerto 4444
    int fd_escucha = inicServ("4444");
    if (fd_escucha == -1) {
        printf("Error iniciando s{ervidor\n");
        return 1;
    }

    // Loop principal: acepta conexiones y crea un hilo por cada una
    while (1) {
        int* fd_cliente = malloc(sizeof(int));
        *fd_cliente = accept(fd_escucha, NULL, NULL);

        if (*fd_cliente == -1) {
            perror("accept");
            free(fd_cliente);
            continue;
        }

        pthread_t hilo;
        pthread_create(&hilo, NULL, atender_cliente, fd_cliente);
        pthread_detach(hilo);
    }

    return 0;
}
}

