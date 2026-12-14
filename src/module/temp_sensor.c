/*
 * temp_sensor.c - Driver de sensor virtual de temperatura
 * interfaces:
 *      /proc/temp_sensor
 *      /dev/temp_sensor
 * configuração de limites, consulta de temperatura, estatisticas, e ioctl
 * 
 * EQUIPE:
 *      Evellyn Cipriano
 *      Maria Eduarda Santos
 *      Leonardo Furlan Berton
 */

/* Cabecalhos do kernel (nao usamos stdio.h porque este codigo roda dentro do nucleo) */
#include <linux/init.h>      /* Macros de inicializacao e saida (__init, __exit, module_init, module_exit) */
#include <linux/kernel.h>    /* Funcoes de log do kernel como pr_info() e pr_err() */
#include <linux/module.h>    /* Definicoes basicas de modulo carregavel e macros MODULE_* */
#include <linux/proc_fs.h>   /* Funcoes proc_create() e proc_remove() para criar/remover entradas em /proc */
#include <linux/seq_file.h>  /* API seq_file para montar a saida de texto ao ler /proc/temp_sensor */
#include <linux/string.h>    /* Funcoes de string do kernel, como strcmp() */
#include <linux/uaccess.h>   /* copy_from_user() para copiar dados do espaco de usuario para o kernel */
#include <linux/fs.h>       /* Operações de arquivos e dispositivos */
#include <linux/cdev.h>     /* Registro de dispositivo de caracteres*/
#include <linux/device.h>   /* Classes e dispositivos no modelo */
#include <linux/err.h>      /* Ponteiros de erros*/
#include <linux/ioctl.h>    /* Macros de comando ioctl*/
#include <linux/mutex.h>    /* Exclusão mutua em contexto de processo*/
#include <linux/compat.h>   /* Compatibilidade com processo de 32 bits*/
#include <linux/workqueue.h>  /* Trabalhos assincronos e atrasados*/
#include <linux/jiffies.h>  /* Conversão de tempo em  jiffies*/
#include <linux/random.h> /* Geracao de numeros aleatorios*/

// compartilha comando ioctl
#include "temp_sensor_ioctl.h"


#define PROC_NAME "temp_sensor"  /* Nome do arquivo que vai aparecer em /proc/temp_sensor */
#define DEVICE_NAME "temp_sensor" /* Nomeando dispositivo que será disponibilizado em /dev/*/
#define CLASS_NAME "temp_sensor" /* Nomeando a classe que o dispositivo pertence*/
#define PROC_BUF_MAX 128         /* Tamanho maximo do buffer usado para ler comandos enviados pelo usuario */
#define DEV_BUF_MAX 128          /* Capacidade do buffer de escrita do dispositivo*/
#define READ_BUF_MAX 32         /* Capacidade do buffer textual de leitura*/

#define SENSOR_TEMP_MIN (-50)   // Menor temperatura aceita pelo driver (CELSIUS)
#define SENSOR_TEMP_MAX 150       // Maior temperatura aceita pelo driver      
#define DEFAULT_INTERVAL_MS 5000 // Intervalo inicial de 5s
#define MIN_INTERVAL_MS 100     // Menor intervalo 
#define MAX_INTERVAL_MS 60000   // Maior intervalo
#define GENERATED_TEMP_MIN 0    // Menor temperatura produzida automaticamente
#define GENERATED_TEMP_MAX 60 // Maior temperatura produzida automaticamente


/* Metadados do modulo exigidos/usados pelo kernel */
MODULE_LICENSE("GPL");
MODULE_AUTHOR("Maria e Equipe - UTFPR");
MODULE_DESCRIPTION("Modulo de kernel para sensor virtual de temperatura");
MODULE_VERSION("1.0");

/* Ponteiro para a entrada criada em /proc/temp_sensor */
static struct proc_dir_entry *proc_entry;

/* Estado simulado do sensor e estatisticas guardadas na memoria do kernel */
static int current_temp_c = 25;         /* Temperatura atual simulada (em graus Celsius) */
static int min_temp_c = 10;             /* Limite minimo permitido */
static int max_temp_c = 45;             /* Limite maximo permitido */
static unsigned long proc_reads = 0;    /* Quantas vezes /proc/temp_sensor foi lido */
static unsigned long proc_writes = 0;   /* Quantas vezes /proc/temp_sensor recebeu escrita valida */
static unsigned long alert_count = 0;   /* Contador de alertas (preparado para etapas seguintes) */

//Estatisticas do uso do dispositivo
static unsigned long dev_opens = 0;
static unsigned long dev_releases = 0;
static unsigned long dev_reads = 0; 
static unsigned long dev_writes = 0; 
static unsigned long dev_ioctls = 0; 

static dev_t sensor_dev;  /* armazena o numero de identificação do dispositivo no kernel*/
static struct cdev sensor_cdev; /* representa o dispositivo de caractere*/
static struct class *sensor_class; /* ponteiro para classe do dispositivo*/
static struct device *sensor_device; /* ponteiro para representacao do dispositivo*/

//mutex pra proteger o estado do sensor
static DEFINE_MUTEX(sensor_lock); // Protege estado, configurações e contadores
static unsigned int interval_ms = DEFAULT_INTERVAL_MS; // Intervalo de coleta
static struct delayed_work sensor_work; // Estrutura da coleta periodica
static bool collect_enabled = false; // Impede reagendar durante execução


/*
   Altera o limite inferior. 
   Retorna -ERANGE se fora da faixa e -EINVAL se não for menor que o limite inferior
   **função chamadora deve possuir mutex
*/
static int temp_set_min(int novo){
    int resul = 0;

    //verifica se o valor esta fora da faixa permitida
    if(novo < SENSOR_TEMP_MIN || novo > SENSOR_TEMP_MAX){
        return -ERANGE; //valor fora da faixa aceita
    }

    //Impede que o limite inferior seja igual ou maior que o superior
    if(novo >= max_temp_c){
        resul = -EINVAL; //argumento invalido
    }else{
        min_temp_c = novo; //atualiza limite inferior
        pr_info("TEMP_SENSOR: novo min %d\n", min_temp_c); //registra no log do kernel
    }

    return resul;
}
/*
    Altera limite superior. Exige que o valor seja maior que o limite inferior e dentro da faixa suportada
    **função chamadora deve possuir mutex
*/
static int temp_set_max(int novo){
    int resul = 0;

    //verifica se o valor esta fora da faixa permitida
    if(novo < SENSOR_TEMP_MIN || novo > SENSOR_TEMP_MAX){
        return -ERANGE; //valor fora da faixa aceita
    }

    // Impede que o limite superior seja igual ou menor que o inferior
    if(novo <= min_temp_c){
        resul = -EINVAL; //argumento invalido
    }else{
        max_temp_c = novo; //atualiza limite superior validade
        pr_info("TEMP_SENSOR: novo max %d\n", max_temp_c); //registra no log do kernel
    }

    return resul;
}

/* 
    Atualiza a temperatura, manual ou automatica.
    Valores fora do limite incrementa o contador de alerta

    **função chamadora deve possuir mutex
*/
static int temp_set_current(int novo){

    // Valida a temperatura, verificando se esta dentro da faixa
    if(novo < SENSOR_TEMP_MIN || novo > SENSOR_TEMP_MAX){
        return -ERANGE; // valor fora da faixa suportada
    }

    // substitui a temperatura compartilhada pelo valor validado
    current_temp_c = novo;

    // Verifica se a temperatura esta fora dos limites
    if(current_temp_c < min_temp_c ||
       current_temp_c > max_temp_c){

        alert_count++; // conta atualizações fora do limites

        pr_warn("TEMP_SENSOR: temperatura fora dos limites: %d\n",
                current_temp_c); // registra alerta de temperatura fora do limite
    }

    return 0;
}

/* Gera temperatura entre GENERATED_TEMP_MAX e  GENERATED_TEMP_MIN, inclusive*/
static int temp_generate(void){
        //retorna um numero aleatorio sem sinal de 32bits
    return GENERATED_TEMP_MIN + (int)get_random_u32_below(GENERATED_TEMP_MAX - GENERATED_TEMP_MIN + 1);
}


/* Gera temperatura e agenda proxima execução*/
static void temp_collect_work(struct work_struct *work){
    int nova_temperatura;

    //regiao critica
    mutex_lock(&sensor_lock);
    //verifica se a coleta ta desabilitada, se tiver sai sem reagendar proxima coleta
    if(!collect_enabled){
        mutex_unlock(&sensor_lock); // libera o mutex pra permitir acesso por outras tarefas
        return;
    }
    //gera nova temperatura
    nova_temperatura = temp_generate();
    //atualiza temperatura e verifica alerta
    temp_set_current(nova_temperatura);
    //agenda proxima coleta
    schedule_delayed_work(&sensor_work, msecs_to_jiffies(interval_ms));

    //fim regiao critica
    mutex_unlock(&sensor_lock);
}

/*altera o intervalo de coleta*/
static int temp_set_interval(__u32 novo){
    //valida intervalo
    if(novo < MIN_INTERVAL_MS || novo > MAX_INTERVAL_MS){
        return -ERANGE;
    }
    //atualiza o intervalo
    interval_ms = novo;
    //reagenda colete caso esteja habilita
    if(collect_enabled){
        mod_delayed_work(system_wq, &sensor_work, msecs_to_jiffies(interval_ms));
    }
    pr_info("TEMP_SENSOR: novo intervalo configurado: %u ms\n", interval_ms);
    return 0;
}

/* IOCTL - zerar estatisticas do sensor
    não altera a temperatura, nem limites
*/
static void temp_reset_stats(void){
    //Inicio da regiao critica
    mutex_lock(&sensor_lock);
    //zerar os contadores proc
    proc_reads = 0;
    proc_writes = 0;
    //sensor
    alert_count = 0;

    //Zerar estatisticas do dispositivo
    dev_opens = 0;
    dev_releases = 0;
    dev_reads = 0;
    dev_writes = 0;
    dev_ioctls = 0;

    //Fim da regiao critica
    mutex_unlock(&sensor_lock);
}

/*
 * temp_command:
 * Analisa e executa comandos textuais vindos de /proc ou /dev.
 * Formato esperado: "<comando> <valor>" (ex.: "min 15", "max 50", "temp 30", "interval 2000").
 * **Funcao chamadora deve possuir sensor_lock adquirido.**
 */
static int temp_command(char *kbuf){
    char *cmd, *cvalor; /* Ponteiros para o nome do comando e para o argumento textual */
    int valor, resul; /* Valor numerico convertido e codigo de retorno das funcoes */

    /* Remove espacos em branco e quebras de linha nas extremidades da entrada */
    kbuf = strim(kbuf);
    /* Separa o primeiro token por espaco ou tab; kbuf aponta para o restante */
    cmd = strsep(&kbuf, " \t");

    /* Garante que existe comando e algum argumento apos ele */
    if(!cmd || !kbuf){
        return -EINVAL; /* Rejeita entrada sem comando ou sem argumento */
    }

    cvalor = strim(kbuf); /* Limpa espacos ao redor do argumento */
    
    resul = kstrtoint(cvalor,10,&valor); /* Converte o argumento decimal para inteiro */

    if(resul < 0){ /* Verifica se a conversao numerica falhou */
        return resul;
    }
    /* Despacha o comando para a funcao correspondente */
    if(strcmp(cmd, "min") == 0){
        return temp_set_min(valor);
    }else if(strcmp(cmd, "max") == 0){
        return temp_set_max(valor);
    }else if(strcmp(cmd, "temp") == 0){
        return temp_set_current(valor);
    }else if(strcmp(cmd, "interval") == 0){
        if(valor < 0){ /* Rejeita valores negativos para intervalo */
            return -ERANGE; /* Valor fora da faixa */
        }
        return temp_set_interval((__u32)valor);
    }

    /* Comando nao reconhecido */
    return -EINVAL;

}


/*
 * temp_proc_show:
 * Executada ao ler /proc/temp_sensor (ex.: "cat /proc/temp_sensor").
 * Incrementa o contador de leituras do /proc e escreve o estado e estatisticas atuais.
 */
static int temp_proc_show(struct seq_file *m, void *v)
{
    /* Entra na regiao critica para ler os dados compartilhados */
    mutex_lock(&sensor_lock);
    proc_reads++;
    seq_printf(m, "temperatura_atual_c: %d\n", current_temp_c);
    seq_printf(m, "limite_min_c: %d\n", min_temp_c);
    seq_printf(m, "limite_max_c: %d\n", max_temp_c);
    seq_printf(m, "leituras_proc: %lu\n", proc_reads);
    seq_printf(m, "escritas_proc: %lu\n", proc_writes);
    seq_printf(m, "total_alertas: %lu\n", alert_count);
    seq_printf(m, "intervalo_coleta_ms: %u\n", interval_ms);
    seq_printf(m, "abertura_dev: %lu\n", dev_opens);
    seq_printf(m, "liberacoes_dev: %lu\n", dev_releases);
    seq_printf(m, "leituras_dev: %lu\n", dev_reads);
    seq_printf(m, "escritas_dev: %lu\n", dev_writes);
    seq_printf(m, "consultas_ioctl: %lu\n", dev_ioctls);
    /* Sai da regiao critica */
    mutex_unlock(&sensor_lock);
    return 0; /* 0 indica sucesso */
}

/*
 * temp_proc_open:
 * Vincula a abertura de /proc/temp_sensor a temp_proc_show usando single_open().
 */
static int temp_proc_open(struct inode *inode, struct file *file)
{
    return single_open(file, temp_proc_show, NULL);
}

/*
 * temp_proc_write:
 * Executada ao escrever em /proc/temp_sensor, por exemplo:
 *   echo "min 15" > /proc/temp_sensor
 *   echo "max 50" > /proc/temp_sensor
 *
 * Valida o tamanho, copia os bytes do espaco de usuario com copy_from_user()
 * e executa o comando em temp_command().
 */
static ssize_t temp_proc_write(struct file *file, const char __user *ubuf,
                   size_t count, loff_t *ppos)
{
    char kbuf[PROC_BUF_MAX]; /* Buffer na memoria do kernel */

    int resul;

    if(count == 0 || count >= sizeof(kbuf)){ /* Valida tamanho de entrada e reserva espaco para '\0' */
        return -EINVAL;
    }
    if(copy_from_user(kbuf,ubuf, count)){ /* Copia dados do espaco de usuario para o kernel */
        return -EFAULT;
    }
    if(memchr(kbuf, '\0', count)) /* Rejeita bytes nulos dentro do buffer recebido */
    {
        return -EINVAL;
    }
    
    /* Fecha a string com '\0' para poder ler com sscanf/strcmp */
    kbuf[count] = '\0';

    /* Regiao critica para executar o comando e atualizar o contador de escritas */
mutex_lock(&sensor_lock);

resul = temp_command(kbuf);

if(resul < 0){
    mutex_unlock(&sensor_lock);
    return resul;
}

proc_writes++; /* Registra que a escrita foi aceita */

mutex_unlock(&sensor_lock);

return count; /* Retorna quantos bytes foram consumidos */
}

/* Tabela que associa as operacoes de arquivo de /proc/temp_sensor as funcoes do modulo */
static const struct proc_ops temp_proc_ops = {
    .proc_open    = temp_proc_open,
    .proc_read    = seq_read,
    .proc_lseek   = seq_lseek,
    .proc_release = single_release,
    .proc_write   = temp_proc_write,
};

/*
 * temp_dev_open:
 * Chamada quando uma aplicacao abre /dev/temp_sensor.
 * Configura o descritor como nao reposicionavel e contabiliza a abertura.
 */
static int temp_dev_open(struct inode *inode, struct file *file){
    int resul; /* Armazena o retorno de nonseekable_open() */

    resul = nonseekable_open(inode, file); /* Desabilita reposicionamento do ponteiro no arquivo */
    if(resul<0){
        return resul; /* Propaga codigo de erro em caso de falha */
    }

    /* Regiao critica para incrementar contador de aberturas */
    mutex_lock(&sensor_lock);
    dev_opens++;
    mutex_unlock(&sensor_lock);

    /* Registra no log do kernel a abertura do dispositivo */
    pr_info("TEMP_SENSOR: dispositivo aberto\n");

    return 0; /* Sucesso */
}
/*
 * temp_dev_release:
 * Chamada quando a ultima referencia de arquivo aberto em /dev/temp_sensor e fechada.
 * Atualiza o contador de liberacoes e registra o fechamento no log do kernel.
 */
static int temp_dev_release(struct inode *inode, struct file *file){
    /* Regiao critica para incrementar contador de liberacoes */
    mutex_lock(&sensor_lock);
    dev_releases++;
    /* Fim da regiao critica */
    mutex_unlock(&sensor_lock);

    /* Registra o fechamento no log do kernel */
    pr_info("TEMP_SENSOR: dispositivo fechado\n");
    return 0;
}

/*
 * temp_dev_read:
 * Chamada quando uma aplicacao le /dev/temp_sensor.
 * Formata a temperatura atual em texto e envia para o espaco de usuario.
 */
static ssize_t temp_dev_read(struct file *file, char __user *ubuf, size_t count, loff_t *ppos){

    char kbuf[READ_BUF_MAX]; /* Buffer temporario no kernel para formatar a temperatura */
    int len; /* Quantidade de caracteres formatados em kbuf */
    int temperatura; /* Copia local da temperatura atual */
    ssize_t resul; /* Retorno da transferencia para o espaco de usuario */

    /* Regiao critica para ler a temperatura atual */
    mutex_lock(&sensor_lock);
    temperatura = current_temp_c;
    mutex_unlock(&sensor_lock);


    /* Converte a temperatura inteira para string com quebra de linha */
    len = scnprintf(kbuf,sizeof(kbuf), "%d\n", temperatura);

    /* Copia os dados para o buffer do usuario respeitando *ppos e count */
    resul = simple_read_from_buffer(ubuf,count,ppos,kbuf,len);
    if(resul > 0){
        /* Contabiliza leitura apenas quando bytes foram efetivamente lidos */
        mutex_lock(&sensor_lock);
        dev_reads++;
        mutex_unlock(&sensor_lock);
    }
    return resul;
}

/*
 * temp_dev_write:
 * Chamada quando uma aplicacao escreve um comando em /dev/temp_sensor.
 * Valida o buffer, copia do espaco de usuario e executa temp_command().
 */
static ssize_t temp_dev_write(struct file *file, const char __user *ubuf, size_t count, loff_t *ppos){
    char kbuf[DEV_BUF_MAX]; /* Buffer de comando no espaco do kernel */
    int resul; /* Resultado da execucao do comando */
    if(count == 0){ /* Escrita vazia nao consome bytes nem altera estado */
        return 0;
    }
    if(count >= sizeof(kbuf)){ /* Impede entrada maior que a capacidade do buffer */
        return -E2BIG;
    }
    if(copy_from_user(kbuf, ubuf,count)){ /* Copia bytes do espaco de usuario para o kernel */
        return -EFAULT;
    }
    if(memchr(kbuf, '\0', count)){ /* Rejeita caracteres nulos no meio da entrada */
        return -EINVAL;
    }
    kbuf[count] = '\0'; /* Finaliza a string com '\0' */

    /* Regiao critica para interpretar o comando e atualizar estatisticas de escrita */
mutex_lock(&sensor_lock);

resul = temp_command(kbuf); /* Interpreta e executa o comando */

if(resul < 0){
    mutex_unlock(&sensor_lock);
    return resul;
}

dev_writes++; /* Contabiliza escrita valida no dispositivo */

mutex_unlock(&sensor_lock);

return count; /* Quantidade de bytes consumidos */

}

/*
 * temp_dev_ioctl:
 * Trata os comandos ioctl definidos em temp_sensor_ioctl.h para consulta e configuracao
 * via /dev/temp_sensor (temperatura atual, reset de estatisticas, alertas e intervalo).
 */
static long temp_dev_ioctl(struct file *file, unsigned int cmd, unsigned long arg){
    __s32 temperatura;
    __u64 alertas;
    __u32 intervalo;
    int resul;

    void __user *uarg = (void __user *)arg; /* Ponteiro no espaco de usuario passado no ioctl */
    switch(cmd){
        case TEMP_GET_CURRENT:
            if(!(file->f_mode & FMODE_READ)){ /* Verifica permissao de leitura no descritor */
                return -EBADF;
            }

            /* Regiao critica para obter a temperatura atual */
            mutex_lock(&sensor_lock);

            temperatura = current_temp_c;
            mutex_unlock(&sensor_lock); /* Libera regiao critica */

            if(copy_to_user(uarg,&temperatura,sizeof(temperatura))){ /* Envia temperatura para o espaco de usuario */
                return -EFAULT;
            }
            /* Regiao critica para incrementar contador de ioctls */
            mutex_lock(&sensor_lock);
            dev_ioctls++;
            mutex_unlock(&sensor_lock);

            return 0;
        case TEMP_RESET_STATS:
            if(!(file->f_mode & FMODE_WRITE)){ /* Verifica se o dispositivo foi aberto para escrita */
                return -EBADF;
            }
            temp_reset_stats(); /* Zera contadores de estatisticas */
            return 0;

        case TEMP_GET_ALERTS:
            if(!(file->f_mode & FMODE_READ)){ /* Verifica permissao de leitura no descritor */
                return -EBADF;
            }
            /* Regiao critica para ler o contador de alertas */
            mutex_lock(&sensor_lock);
            alertas = alert_count;
            mutex_unlock(&sensor_lock); /* Fim da regiao critica */

            if(copy_to_user(uarg, &alertas, sizeof(alertas))){ /* Envia total de alertas para o usuario */
                return -EFAULT;
            }

            /* Regiao critica para incrementar contador de ioctls */
            mutex_lock(&sensor_lock);
            dev_ioctls++;
            mutex_unlock(&sensor_lock);

            return 0;
        
        case TEMP_SET_INTERVAL:
            if(!(file->f_mode & FMODE_WRITE)){ /* Verifica permissao de escrita no descritor */
                return -EBADF;
            }
            if(copy_from_user(&intervalo, uarg, sizeof(intervalo))){ /* Recebe novo intervalo do usuario */
                return -EFAULT;
            }
            /* Regiao critica para configurar intervalo e atualizar estatistica */
            mutex_lock(&sensor_lock);

            resul = temp_set_interval(intervalo);
            if(resul == 0){
                dev_ioctls++;
            }

            mutex_unlock(&sensor_lock);

            return resul;
        
        case TEMP_GET_INTERVAL:
            if(!(file->f_mode & FMODE_READ)){ /* Verifica permissao de leitura no descritor */
                return -EBADF;
            }

            /* Regiao critica para ler o intervalo atual */
            mutex_lock(&sensor_lock);
            intervalo = interval_ms;
            mutex_unlock(&sensor_lock);

            if(copy_to_user(uarg, &intervalo, sizeof(intervalo))){ /* Envia intervalo atual para o usuario */
                return -EFAULT;
            }

            /* Regiao critica para incrementar contador de ioctls */
            mutex_lock(&sensor_lock);
            dev_ioctls++;
            mutex_unlock(&sensor_lock);

            return 0;

        default:
            return -ENOTTY; /* Comando ioctl nao suportado */
    }
}




/*
 * Tabela de operacoes do dispositivo de caractere (file_operations):
 * associa as chamadas de sistema (open, release, read, write, ioctl) as funcoes do driver.
 */
static const struct file_operations temp_dev_fops= {
    .owner = THIS_MODULE,
    .open = temp_dev_open, /* Funcao de abertura do dispositivo */
    .release = temp_dev_release, /* Funcao de liberacao/fechamento do dispositivo */
    .read = temp_dev_read,
    .write = temp_dev_write,
    .unlocked_ioctl = temp_dev_ioctl, /* Operacao ioctl principal */
    #ifdef CONFIG_COMPAT
        .compat_ioctl = compat_ptr_ioctl, /* Compatibilidade com chamadas 32 bits em kernel 64 bits */
    #endif



};


/*
 * temp_devnode:
 * Define permissoes 0666 no no criado em /dev para permitir acesso sem sudo.
 */
static char *temp_devnode(const struct device *dev, umode_t *mode){

    /* Define permissao de leitura e escrita para todos */
    if(mode){
        *mode = 0666;
    }

    return NULL;
}

/*
 * temp_device_init:
 * Registra o dispositivo de caracteres, cria a classe e disponibiliza /dev/temp_sensor.
 */
static int temp_device_init(void){
    int resul;

    resul = alloc_chrdev_region(&sensor_dev,0,1,DEVICE_NAME); /* Reserva identificacao (major e minor) */
    if(resul < 0){ /* Em caso de erro, registra no log do kernel */
        pr_err("TEMP_SENSOR: falha ao reservar identificacao(major/minor) \n");
        return resul;
    }

    cdev_init(&sensor_cdev,&temp_dev_fops); /* Inicializa o cdev e associa temp_dev_fops */

    sensor_cdev.owner = THIS_MODULE; /* Define o modulo proprietario do dispositivo */

    resul = cdev_add(&sensor_cdev, sensor_dev,1); /* Registra o dispositivo de caractere no kernel */
    if(resul<0){
        pr_err("TEMP_SENSOR: falha no cdev_add \n"); /* Registra mensagem de erro no log do kernel */
        goto err_region; /* Libera a faixa major/minor reservada anteriormente */
    }


    sensor_class = class_create(CLASS_NAME); /* Cria a classe no modelo de dispositivos do kernel */
    if(IS_ERR(sensor_class)){
        resul = PTR_ERR(sensor_class);
        pr_err("TEMP_SENSOR: falha ao criar classe modelo dispositivo\n");
        goto err_cdev;
    }

    sensor_class->devnode = temp_devnode; /* Associa funcao de permissoes do no em /dev */

    sensor_device = device_create(sensor_class, NULL, sensor_dev, NULL, DEVICE_NAME); /* Cria /dev/temp_sensor */
    if(IS_ERR(sensor_device)){
        resul = PTR_ERR(sensor_device);
        pr_err("TEMP_SENSOR: falha ao registrar dispositivo\n");
        goto err_class;
    }

    /* Registra major, minor e criacao do no no log do kernel */
    pr_info("TEMP_SENSOR: major=%u minor=%u \n", MAJOR(sensor_dev), MINOR(sensor_dev));
    pr_info("TEMP_SENSOR: /dev/%s criado\n",DEVICE_NAME);
    return 0;

    /* Tratamento de erro e liberacao ordenada dos recursos alocados */
    err_class:
        class_destroy(sensor_class);
    err_cdev:
        cdev_del(&sensor_cdev);
    err_region:
        unregister_chrdev_region(sensor_dev,1);

    return resul;
}

/*
 * temp_device_exit:
 * Remove o dispositivo, a classe, o cdev e libera os numeros major e minor.
 */
static void temp_device_exit(void){
    device_destroy(sensor_class, sensor_dev); /* Remove o dispositivo da classe */

    class_destroy(sensor_class); /* Remove a classe do dispositivo */

    cdev_del(&sensor_cdev); /* Remove o dispositivo de caractere do kernel */

    unregister_chrdev_region(sensor_dev,1); /* Libera a identificacao major e minor */

    pr_info("TEMP_SENSOR: dispositivo removido \n");
}




/*
 * temp_sensor_init:
 * Executa quando o modulo e carregado no kernel (insmod temp_sensor.ko).
 * Inicializa o trabalho periodico, cria /proc/temp_sensor, registra /dev/temp_sensor
 * e inicia a coleta automatica.
 */
static int __init temp_sensor_init(void)
{
    int resul;

    INIT_DELAYED_WORK(&sensor_work, temp_collect_work); /* Inicializa o trabalho atrasado periodico */

    proc_entry = proc_create(PROC_NAME, 0666, NULL, &temp_proc_ops); /* Cria entrada em /proc/temp_sensor */
    if (!proc_entry) {
        pr_err("temp_sensor: falha ao criar /proc/%s\n", PROC_NAME);
        return -ENOMEM;
    }

    resul = temp_device_init(); /* Registra a interface /dev/temp_sensor */
    if(resul < 0){ /* Desfaz a criacao de /proc caso o registro de /dev falhe */
        proc_remove(proc_entry);
        proc_entry = NULL;
        return resul;
    }
    /* Regiao critica para ativar a coleta periodica e agendar a primeira execucao */
    mutex_lock(&sensor_lock);
    collect_enabled = true; /* Habilita a coleta periodica */
    schedule_delayed_work(&sensor_work, msecs_to_jiffies(interval_ms));
    mutex_unlock(&sensor_lock);

    pr_info("temp_sensor: modulo carregado \n");
    return 0;
}

/*
 * temp_sensor_exit:
 * Executa quando o modulo e removido do kernel (rmmod temp_sensor).
 * Interrompe a coleta periodica, remove /dev/temp_sensor e /proc/temp_sensor.
 */
static void __exit temp_sensor_exit(void)
{

    /* Regiao critica para desabilitar a coleta periodica */
    mutex_lock(&sensor_lock);
    collect_enabled = false;
    mutex_unlock(&sensor_lock);
    cancel_delayed_work_sync(&sensor_work); /* Cancela e aguarda o encerramento do trabalho periodico */

    temp_device_exit(); /* Remove a interface /dev/temp_sensor */

    if (proc_entry) { /* Remove a entrada de /proc se ela existir */
        proc_remove(proc_entry);
        proc_entry = NULL;
    }
    pr_info("temp_sensor: /proc/%s removido e modulo descarregado\n", PROC_NAME);
}

/* Registra as funcoes de entrada e saida do modulo */
module_init(temp_sensor_init);
module_exit(temp_sensor_exit);
