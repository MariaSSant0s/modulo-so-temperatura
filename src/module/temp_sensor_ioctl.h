#ifndef TEMP_SENSOR_IOCTL_H
#define TEMP_SENSOR_IOCTL_H

#include <linux/ioctl.h> //macros para definir comandos ioctl
#include <linux/types.h> // tipos com tamanhos definidos


#define TEMP_MAGIC 'T'  //identificador dos comandos do sensor
#define TEMP_GET_CURRENT _IOR(TEMP_MAGIC, 1, __s32) // consultar temp atual]
#define TEMP_RESET_STATS _IO(TEMP_MAGIC,2) //zerar estatisticas
#define TEMP_GET_ALERTS _IOR(TEMP_MAGIC,3, __u64) // consultar quantidade de alertas
#define TEMP_SET_INTERVAL _IOW(TEMP_MAGIC,4, __u32)//configura intervalo de coleta
#define TEMP_GET_INTERVAL _IOR(TEMP_MAGIC, 5, __u32)//consulta intervalo de coleta

#endif



