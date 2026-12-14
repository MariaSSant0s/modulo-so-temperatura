/*
 * temp_sensor_ioctl.h - Definicoes de comandos ioctl para /dev/temp_sensor
 * Compartilhado entre o modulo de kernel (temp_sensor.c) e a aplicacao de usuario.
 */

#ifndef TEMP_SENSOR_IOCTL_H
#define TEMP_SENSOR_IOCTL_H

#include <linux/ioctl.h> /* Macros _IO, _IOR, _IOW para definir comandos ioctl */
#include <linux/types.h> /* Tipos de largura fixa portaveis entre kernel e usuario (__s32, __u32, __u64) */

/* Caractere magico ('T') para identificar os comandos ioctl deste driver */
#define TEMP_MAGIC 'T'

/* Consulta a temperatura atual simulada (em graus Celsius, __s32) */
#define TEMP_GET_CURRENT  _IOR(TEMP_MAGIC, 1, __s32)

/* Zera os contadores de estatisticas do modulo/dispositivo (sem argumento) */
#define TEMP_RESET_STATS  _IO(TEMP_MAGIC, 2)

/* Consulta o total acumulado de alertas de temperatura fora dos limites (__u64) */
#define TEMP_GET_ALERTS   _IOR(TEMP_MAGIC, 3, __u64)

/* Configura o intervalo de coleta automatica em milissegundos (__u32) */
#define TEMP_SET_INTERVAL _IOW(TEMP_MAGIC, 4, __u32)

/* Consulta o intervalo atual de coleta automatica em milissegundos (__u32) */
#define TEMP_GET_INTERVAL _IOR(TEMP_MAGIC, 5, __u32)

#endif /* TEMP_SENSOR_IOCTL_H */



