/* Cliente em espaco de usuario - Leonardo Furlan Berton */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include "../module/temp_sensor_ioctl.h"

#define DEVICE "/dev/temp_sensor"
#define PROC "/proc/temp_sensor"

/* Retorna 1 para inteiro valido, 0 para entrada invalida e -1 para EOF. */
static int ler_inteiro(const char *mensagem, int *valor)
{
    char linha[128], *fim;
    long n;
    int c;
    printf("%s", mensagem);
    fflush(stdout);
    if (!fgets(linha, sizeof(linha), stdin)) return -1;
    if (!strchr(linha, '\n') && !feof(stdin)) {
        while ((c = getchar()) != '\n' && c != EOF) {}
        return 0;
    }
    errno = 0;
    n = strtol(linha, &fim, 10);
    if (fim == linha || errno || n < INT_MIN || n > INT_MAX) return 0;
    while (*fim == ' ' || *fim == '\t' || *fim == '\n' || *fim == '\r') fim++;
    if (*fim) return 0;
    *valor = (int)n;
    return 1;
}

/* Envia um comando completo ao driver em uma unica escrita. */
static void alterar(const char *comando)
{
    int valor, fd, len, r;
    char buf[64];
    ssize_t n;
    r = ler_inteiro("Informe o valor em Celsius: ", &valor);
    if (r != 1) { puts("Entrada invalida ou encerrada."); return; }
    len = snprintf(buf, sizeof(buf), "%s %d", comando, valor);
    fd = open(DEVICE, O_WRONLY);
    if (fd < 0) { perror("open /dev"); return; }
    n = write(fd, buf, (size_t)len);
    if (n < 0) perror("Comando rejeitado");
    else if (n != len) puts("Erro: escrita incompleta.");
    else puts("Alteracao realizada com sucesso.");
    close(fd);
}

/* Utiliza os mesmos comandos ioctl definidos pelo modulo. */
static void consultar_ioctl(unsigned long comando)
{
    __s32 temperatura;
    __u64 alertas;
    __u32 intervalo;

    int fd = open(DEVICE, comando == TEMP_RESET_STATS ? O_WRONLY : O_RDONLY);
    if (fd < 0) { perror("open /dev"); return; }
    if (comando == TEMP_GET_CURRENT) {
        if (ioctl(fd, comando, &temperatura) < 0) perror("ioctl temperatura");
        else printf("Temperatura atual: %d C\n", (int)temperatura);
    } else if (comando == TEMP_GET_ALERTS) {
        if (ioctl(fd, comando, &alertas) < 0) perror("ioctl alertas");
        else printf("Total de alertas: %llu\n", (unsigned long long)alertas);
    } else if (comando == TEMP_RESET_STATS) {
        if (ioctl(fd, comando) < 0) perror("ioctl reset");
        else puts("Estatisticas zeradas. O fechamento do dispositivo pode incrementar liberacoes_dev.");
    } else if(comando == TEMP_GET_INTERVAL){
        if(ioctl(fd, comando, &intervalo) < 0){
            perror("ioctl intervalo");
        }else{
            printf("Intervalo de coleta: %u ms\n",(unsigned int)intervalo);
        }
    }
    close(fd);
}

/* Le as estatisticas completas pela interface /proc. */
static void estatisticas(void)
{
    char buf[512];
    ssize_t n;
    int fd = open(PROC, O_RDONLY);
    if (fd < 0) { perror("open /proc"); return; }
    while ((n = read(fd, buf, sizeof(buf))) != 0) {
        if (n < 0) {
            if (errno == EINTR) continue;
            perror("read /proc");
            break;
        }
        if (fwrite(buf, 1, (size_t)n, stdout) != (size_t)n) break;
    }
    close(fd);
}

static void configurar_intervalo(void){
    int valor, fd, r;
    __u32 intervalo;

    //solicita intervalo
    r = ler_inteiro("informa intervalo em milissegundos:",&valor);
    //valida entrada
    if(r != 1 || valor < 0){
        puts("Intervalo invalido");
        return;
    }

    intervalo = (__u32)valor;
    //abre dispositvo para escrita
    fd = open(DEVICE, O_WRONLY);

    if(fd < 0){
        perror("open /dev");
        return;
    }

    //envia novo intervalo
    if(ioctl(fd, TEMP_SET_INTERVAL, &intervalo) < 0){
        perror("erro ao configurar intervalo");
    }else{
        printf("intervalo configurado: %u ms \n",(unsigned int)intervalo);
    }
    close(fd);
}

int main(void)
{
    int opcao, r;
    for (;;) {
        puts("\n====================================\n   SENSOR VIRTUAL DE TEMPERATURA\n====================================");
        puts("1. Consultar temperatura atual\n2. Alterar temperatura simulada\n3. Alterar limite minimo\n4. Alterar limite maximo\n5. Consultar total de alertas\n6. Exibir estatisticas completas\n7. Zerar estatisticas\n8. Configurar intervalo de coleta\n9. Consultar intervalo de coleta\n0. Sair");
        r = ler_inteiro("Escolha uma opcao: ", &opcao);
        if (r < 0) break;
        if (!r) { puts("Opcao invalida."); continue; }
        switch (opcao) {
        case 1: consultar_ioctl(TEMP_GET_CURRENT); break;
        case 2: alterar("temp"); break;
        case 3: alterar("min"); break;
        case 4: alterar("max"); break;
        case 5: consultar_ioctl(TEMP_GET_ALERTS); break;
        case 6: estatisticas(); break;
        case 7: consultar_ioctl(TEMP_RESET_STATS); break;
        case 8: configurar_intervalo(); break;
        case 9: consultar_ioctl(TEMP_GET_INTERVAL); break;
        case 0: return EXIT_SUCCESS;
        default: puts("Opcao invalida.");
        }
    }
    return EXIT_SUCCESS;
}
