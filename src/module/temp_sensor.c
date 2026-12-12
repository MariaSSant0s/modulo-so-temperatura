/*]
 * temp_sensor.c - Versao inicial (Frente 1) do modulo de sensor virtual de temperatura.
 * Como ainda nao ha um sensor fisico conectado, os valores ficam guardados em variaveis
 * dentro do kernel e podem ser vistos/alterados pelo arquivo virtual /proc/temp_sensor.
 */

/* Cabecalhos do kernel (nao usamos stdio.h porque este codigo roda dentro do nucleo) */
#include <linux/init.h>      /* Macros de inicializacao e saida (__init, __exit, module_init, module_exit) */
#include <linux/kernel.h>    /* Funcoes de log do kernel como pr_info() e pr_err() */
#include <linux/module.h>    /* Definicoes basicas de modulo carregavel e macros MODULE_* */
#include <linux/proc_fs.h>   /* Funcoes proc_create() e proc_remove() para criar/remover entradas em /proc */
#include <linux/seq_file.h>  /* API seq_file para montar a saida de texto ao ler /proc/temp_sensor */
#include <linux/string.h>    /* Funcoes de string do kernel, como strcmp() */
#include <linux/uaccess.h>   /* copy_from_user() para copiar dados do espaco de usuario para o kernel */

#define PROC_NAME "temp_sensor"  /* Nome do arquivo que vai aparecer em /proc/temp_sensor */
#define PROC_BUF_MAX 128         /* Tamanho maximo do buffer usado para ler comandos enviados pelo usuario */

/* Metadados do modulo exigidos/usados pelo kernel */
MODULE_LICENSE("GPL");
MODULE_AUTHOR("Maria e Equipe - UTFPR");
MODULE_DESCRIPTION("Modulo de kernel para sensor virtual de temperatura");
MODULE_VERSION("0.1");

/* Ponteiro para a entrada criada em /proc/temp_sensor */
static struct proc_dir_entry *proc_entry;

/* Estado simulado do sensor e estatisticas guardadas na memoria do kernel */
static int current_temp_c = 25;         /* Temperatura atual simulada (em graus Celsius) */
static int min_temp_c = 10;             /* Limite minimo permitido */
static int max_temp_c = 45;             /* Limite maximo permitido */
static unsigned long proc_reads = 0;    /* Quantas vezes /proc/temp_sensor foi lido */
static unsigned long proc_writes = 0;   /* Quantas vezes /proc/temp_sensor recebeu escrita valida */
static unsigned long alert_count = 0;   /* Contador de alertas (preparado para etapas seguintes) */

/*
 * temp_proc_show:
 * Chamada quando alguem le /proc/temp_sensor (ex.: "cat /proc/temp_sensor").
 * Atualiza o contador de leituras e escreve os valores atuais na tela.
 */
static int temp_proc_show(struct seq_file *m, void *v)
{
	proc_reads++;
	seq_printf(m, "temperatura_atual_c: %d\n", current_temp_c);
	seq_printf(m, "limite_min_c: %d\n", min_temp_c);
	seq_printf(m, "limite_max_c: %d\n", max_temp_c);
	seq_printf(m, "leituras_proc: %lu\n", proc_reads);
	seq_printf(m, "escritas_proc: %lu\n", proc_writes);
	seq_printf(m, "total_alertas: %lu\n", alert_count);
	return 0; /* 0 indica que deu tudo certo */
}

/*
 * temp_proc_open:
 * Liga a abertura de /proc/temp_sensor a funcao temp_proc_show usando single_open.
 */
static int temp_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, temp_proc_show, NULL);
}

/*
 * temp_proc_write:
 * Chamada quando alguem escreve em /proc/temp_sensor, por exemplo:
 *   echo "min 15" > /proc/temp_sensor
 *   echo "max 50" > /proc/temp_sensor
 *
 * Por seguranca, o kernel nao acessa o ponteiro do usuario (ubuf) diretamente:
 * primeiro valida o tamanho e copia os bytes com copy_from_user().
 */
static ssize_t temp_proc_write(struct file *file, const char __user *ubuf,
			       size_t count, loff_t *ppos)
{
	char kbuf[PROC_BUF_MAX]; /* Buffer na memoria do kernel */
	char cmd[32];            /* Palavra do comando ("min" ou "max") */
	int val = 0;             /* Valor numerico passado junto ao comando */

	/* Evita entrada vazia ou maior que o buffer (deixando espaco para '\0') */
	if (count == 0 || count >= PROC_BUF_MAX)
		return -EINVAL;

	/* Copia com seguranca do espaco de usuario para o espaco de nucleo */
	if (copy_from_user(kbuf, ubuf, count))
		return -EFAULT;

	/* Fecha a string com '\0' para poder ler com sscanf/strcmp */
	kbuf[count] = '\0';

	/* Espera exatamente um comando (texto) seguido de um numero inteiro */
	if (sscanf(kbuf, "%31s %d", cmd, &val) != 2)
		return -EINVAL;

	/* Valida e atualiza o limite pedido sem deixar min >= max */
	if (strcmp(cmd, "min") == 0) {
		if (val >= max_temp_c)
			return -EINVAL;
		min_temp_c = val;
	} else if (strcmp(cmd, "max") == 0) {
		if (val <= min_temp_c)
			return -EINVAL;
		max_temp_c = val;
	} else {
		return -EINVAL; /* Comando desconhecido */
	}

	proc_writes++; /* Registra que a escrita foi aceita */
	return count;  /* Retorna quantos bytes foram consumidos */
}

/* Tabela que diz ao kernel quais funcoes rodam ao abrir, ler, posicionar, fechar ou escrever */
static const struct proc_ops temp_proc_ops = {
	.proc_open    = temp_proc_open,
	.proc_read    = seq_read,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
	.proc_write   = temp_proc_write,
};

/*
 * temp_sensor_init:
 * Executa quando o modulo e carregado no kernel (insmod temp_sensor.ko).
 * Cria o arquivo /proc/temp_sensor.
 */
static int __init temp_sensor_init(void)
{
	proc_entry = proc_create(PROC_NAME, 0666, NULL, &temp_proc_ops);
	if (!proc_entry) {
		pr_err("temp_sensor: falha ao criar /proc/%s\n", PROC_NAME);
		return -ENOMEM;
	}

	pr_info("temp_sensor: modulo carregado e /proc/%s criado\n", PROC_NAME);
	return 0;
}

/*
 * temp_sensor_exit:
 * Executa quando o modulo e removido do kernel (rmmod temp_sensor).
 * Remove /proc/temp_sensor para nao deixar nada pendente no kernel.
 */
static void __exit temp_sensor_exit(void)
{
	if (proc_entry) {
		proc_remove(proc_entry);
		proc_entry = NULL;
	}
	pr_info("temp_sensor: /proc/%s removido e modulo descarregado\n", PROC_NAME);
}

/* Registra as funcoes de entrada e saida do modulo */
module_init(temp_sensor_init);
module_exit(temp_sensor_exit);
