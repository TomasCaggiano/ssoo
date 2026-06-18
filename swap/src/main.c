#include <utils/hello.h>
#include <utils/connect.h>
#include <commons/config.h>

void init_swap(char* path);

int main(int argc, char* argv[])
{
    saludar("swap");

    int fd_conexion = creaConex("127.0.0.1","4444");

    handC(fd_conexion, MODULO_SWAP);

    printf("Handshake exitoso\n");

    t_config* config = config_create(argv[1]);

    char* path = config_get_string_value(config, "SWAP_FILE_PATH");
    int swap_size = config_get_int_value(config, "SWAP_FILE_SIZE");
    int block_size = config_get_int_value(config, "BLOCK_SIZE");

    printf("PATH: %s\n", path);
    printf("SWAP_SIZE: %d\n", swap_size);
    printf("BLOCK_SIZE: %d\n", block_size);
    init_swap(path);

    while(1);

    

    return 0;
}

void init_swap(char* path)
{
    printf("Creando swap en %s\n", path);

    FILE* swap_file = fopen(path, "wb+");

    if (swap_file == NULL) {
        perror("Error creando swap file");
        exit(1);
    }

    printf("Swap creado correctamente\n");

    fclose(swap_file);
}