/*
 * temp_sensor.c - Driver de sensor virtual de temperatura
 * interfaces:
 *      /proc/temp_sersor
 *      /dev/temp_sensor
 * configuração de limites, consulta de temperatura, estatisticas, e iotcl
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
    Interpreta comandos textuais: min, max, temp e interval
*/
static int temp_command(char *kbuf){
    char *cmd, *cvalor; //Ponteiros para comando e argumento dentro do buffer
    int valor, resul; //Valor convertido para inteiro e resultado da conversao

    //Remove espaços do inicio e fim
    kbuf = strim(kbuf);
    //Separa a primeira palabra por espaco ou tab (kbuf apontara para o restante)
    cmd = strsep(&kbuf, " \t");

    //Verifica se tem argumento valido
    if(!cmd || !kbuf){
        return -EINVAL; //Rejeita argumento  ou comando invalido
    }

    cvalor = strim(kbuf);//Remove espaços das extremidades do argumento
    
    resul = kstrtoint(cvalor,10,&valor);//Converte o texto decimal em inteiro

    if(resul < 0){ // Verifica se a operação foi bem sucedida
        return resul;
    }
    //Identifica comando textual e delega para respectiva função
    if(strcmp(cmd, "min") == 0){
        return temp_set_min(valor);
    }else if(strcmp(cmd, "max") == 0){
        return temp_set_max(valor);
    }else if(strcmp(cmd, "temp") == 0){
        return temp_set_current(valor);
    }else if(strcmp(cmd, "interval") == 0){
        if(valor < 0){ //Rejeita valores negativos
            return -ERANGE; // Valor fora da faixa
        }
        return temp_set_interval((__u32)valor);
    }

    //Rejeita comando inválido
    return -EINVAL;

}


/*
 * temp_proc_show:
 * Chamada quando alguem le /proc/temp_sensor (ex.: "cat /proc/temp_sensor").
 * Atualiza o contador de leituras e escreve os valores atuais na tela.
 */
static int temp_proc_show(struct seq_file *m, void *v)
{
    //regiao critica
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
    //fim sessao critica
    mutex_unlock(&sensor_lock);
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

    int resul;

    if(count == 0 || count >= sizeof(kbuf)){ //valida o tamanho recebido
        return -EINVAL;
    }
    if(copy_from_user(kbuf,ubuf, count)){//copia dados dos users
        return -EFAULT;
    }
    if(memchr(kbuf, '\0', count))//rejeita terminadores nulos
    {
        return -EINVAL;
    }
    //char cmd[32];            /* Palavra do comando ("min" ou "max") */
    //int val = 0;             /* Valor numerico passado junto ao comando */
    /* Evita entrada vazia ou maior que o buffer (deixando espaco para '\0') */
    //if (count == 0 || count >= PROC_BUF_MAX)
    //  return -EINVAL;

    /* Copia com seguranca do espaco de usuario para o espaco de nucleo */
    //if (copy_from_user(kbuf, ubuf, count))
    //  return -EFAULT;

    /* Fecha a string com '\0' para poder ler com sscanf/strcmp */
    kbuf[count] = '\0';

    // Parte Leo - sincronizacao da escrita e estatisticas
mutex_lock(&sensor_lock);

resul = temp_command(kbuf);

if(resul < 0){
    mutex_unlock(&sensor_lock);
    return resul;
}

proc_writes++; /* Registra que a escrita foi aceita */

mutex_unlock(&sensor_lock);

return count; /* Retorna quantos bytes foram consumidos */  /* Retorna quantos bytes foram consumidos */
}

/* Tabela que diz ao kernel quais funcoes rodam ao abrir, ler, posicionar, fechar ou escrever */
static const struct proc_ops temp_proc_ops = {
    .proc_open    = temp_proc_open,
    .proc_read    = seq_read,
    .proc_lseek   = seq_lseek,
    .proc_release = single_release,
    .proc_write   = temp_proc_write,
};

/* dev open - abertura do sensor
    executada quando uma aplicação abrir /dev/temp_sensor
*/
static int temp_dev_open(struct inode *inode, struct file *file){
    int resul; // armanzenara o resultado 

    resul = nonseekable_open(inode, file); //desabilita o reposicionamento do ponteiro
    if(resul<0){
        return resul;//em caso de erro, retornara paro o kernel o codigo do erro
    }

    //regiao critica
    mutex_lock(&sensor_lock);
    dev_opens++;
    mutex_unlock(&sensor_lock);

    /*registrar no log do kernel a abertura*/
    pr_info("TEMP_SENSOR: dispositivo aberto\n");

    return 0; //retorno de sucesso
}
/* release
    informa o nucleo qnd a ultima ref de arquivo aberto foi liberada
*/
static int temp_dev_release(struct inode *inode, struct file *file){
    //regiao critia
    mutex_lock(&sensor_lock);
    dev_releases++;
    //fim da região critica
    mutex_unlock(&sensor_lock);

    //registrar o fechamento no log do kernel
    pr_info("TEMP_SENSOR: dispositivo fechado\n");
    return 0;
}

/* read - envia a temperatura atual para esp user*/
static ssize_t temp_dev_read(struct file *file, char __user *ubuf, size_t count, loff_t *ppos){

    //buffer temporario do kernel
    char kbuf[READ_BUF_MAX];
    //quantidade de caracteres
    int len;
    int temperatura;
    ssize_t resul;

    //regiao critica
    mutex_lock(&sensor_lock);
    temperatura = current_temp_c;
    mutex_unlock(&sensor_lock);


    //converter a temp em string
    len = scnprintf(kbuf,sizeof(kbuf), "%d\n", temperatura);

    //copia os dados para o user
    resul = simple_read_from_buffer(ubuf,count,ppos,kbuf,len);
    if(resul > 0){
        mutex_lock(&sensor_lock);
        dev_reads++;
        mutex_unlock(&sensor_lock);
    }
    return resul;
}

/* write alterar conf sensor*/
static ssize_t temp_dev_write(struct file *file, const char __user *ubuf, size_t count, loff_t *ppos){
    //buffer kernel
    char kbuf[DEV_BUF_MAX];
    int resul;
    //escrita vazio
    if(count == 0){
        return 0;
    }
    //impedir usuario envie mais dados que o buffer suporta
    if(count >= sizeof(kbuf)){
        return -E2BIG;
    }
    //copia bytes do espaco user para kernel
    if(copy_from_user(kbuf, ubuf,count)){
        return -EFAULT;
    }
    //rejeita caracteres nulos
    if(memchr(kbuf, '\0', count)){
        return -EINVAL;
    }
    //adiciona terminador da string
    kbuf[count] = '\0';

    // Parte Leo - sincronizacao da escrita e estatisticas
mutex_lock(&sensor_lock);

//interpreta e executa o comando
resul = temp_command(kbuf);

if(resul < 0){
    mutex_unlock(&sensor_lock);
    return resul;
}

dev_writes++;

mutex_unlock(&sensor_lock);

return count; //quantidade de bytes consumidos

}

static long temp_dev_ioctl(struct file *file, unsigned int cmd, unsigned long arg){
    __s32 temperatura;
    __u64 alertas;
    __u32 intervalo;
    int resul;

    //ponteiro para espaco do usuario
    void __user *uarg = (void __user *)arg;
    switch(cmd){
        case TEMP_GET_CURRENT:
            if(!(file->f_mode & FMODE_READ)){ //verifica permissao de leitura
                return -EBADF;
            }

            //regiao critica 
            mutex_lock(&sensor_lock);

            temperatura = current_temp_c;
            //libera regiao critica
            mutex_unlock(&sensor_lock);

            //enviar temperatura para espaco do usuario
            if(copy_to_user(uarg,&temperatura,sizeof(temperatura))){
                return -EFAULT;
            }
            //regiao critica
            mutex_lock(&sensor_lock);
            dev_ioctls++;
            mutex_unlock(&sensor_lock);

            return 0;
        case TEMP_RESET_STATS:
            //verifica se o dispositivo foi aberto pra escrita
            if(!(file->f_mode & FMODE_WRITE)){
                return -EBADF;
            }
            temp_reset_stats();
            return 0;

        case TEMP_GET_ALERTS:
            if(!(file->f_mode & FMODE_READ)){ //verifica permissao de leitura
                return -EBADF;
            }
            //sessao critica
            mutex_lock(&sensor_lock);
            alertas = alert_count;
            //fim da sessao critica
            mutex_unlock(&sensor_lock);

            //enviar para user
            if(copy_to_user(uarg, &alertas, sizeof(alertas))){
                return -EFAULT;
            }

            //regiao critica
            mutex_lock(&sensor_lock);
            dev_ioctls++;
            mutex_unlock(&sensor_lock);

            return 0;
        
        case TEMP_SET_INTERVAL:
            //verifica permissao de escrita
            if(!(file->f_mode & FMODE_WRITE)){
                return -EBADF;
            }
            //recebe intervalo do user
            if(copy_from_user(&intervalo, uarg, sizeof(intervalo))){
                return -EFAULT;
            }
            //regiao critica
            mutex_lock(&sensor_lock);

            resul = temp_set_interval(intervalo);
            if(resul == 0){
                dev_ioctls++;
            }

            mutex_unlock(&sensor_lock);

            return resul;
        
        case TEMP_GET_INTERVAL:
            //verifica permissao de leitura
            if(!(file->f_mode & FMODE_READ)){
                return -EBADF;
            }

            //secao critica
            mutex_lock(&sensor_lock);
            intervalo = interval_ms;
            mutex_unlock(&sensor_lock);

            //envia o intervalo para user
            if(copy_to_user(uarg, &intervalo, sizeof(intervalo))){
                return -EFAULT;
            }

            //regiao critica
            mutex_lock(&sensor_lock);
            dev_ioctls++;
            mutex_unlock(&sensor_lock);

            return 0;

        default:
            return -ENOTTY;
    }
}




/* tabela de operacoes do dispositivo
    ssocia a syscall as funções do driver

*/
static const struct file_operations temp_dev_fops= {
    .owner = THIS_MODULE,
    .open = temp_dev_open, //funcao de abertura de dispositivo
    .release = temp_dev_release, //informa liberação 
    .read = temp_dev_read,
    .write = temp_dev_write,
    //operacoes ioctl
    .unlocked_ioctl = temp_dev_ioctl,
    #ifdef CONFIG_COMPAT
        .compat_ioctl = compat_ptr_ioctl,
    #endif



};


/* Parte Leo - permite acesso ao dispositivo sem sudo */
static char *temp_devnode(const struct device *dev, umode_t *mode){

    // Define permissao de leitura e escrita para todos
    if(mode){
        *mode = 0666;
    }

    return NULL;
}

/* temp_device_init 
    registrar o dispositivo de caracteres 
    e disponibilizar a interface /dev/temp_sensor
*/
static int temp_device_init(void){
    int resul;

    //reservar a identificação(major e minor)
    resul = alloc_chrdev_region(&sensor_dev,0,1,DEVICE_NAME);
    if(resul < 0){ //em caso de erro, log no kernel
        pr_err("TEMP_SENSOR: falha ao reservar identificacao(major/minor) \n");
        return resul;
    }

    //inicializar o dispositvo de caracteres e associa as operações do temp_dev_fops
    cdev_init(&sensor_cdev,&temp_dev_fops);

    //define o modulo proprietario
    sensor_cdev.owner = THIS_MODULE;

    //registra o disp. caractere no kernel
    resul = cdev_add(&sensor_cdev, sensor_dev,1);
    if(resul<0){
        pr_err("TEMP_SENSOR: falha no cdev_add \n"); // registra msg de erro no log kernel
        goto err_region; // direciona a execução para o trecho de liverar a identificação reservada dos major/minor
    }


    //criar classe modelo de dispositivo
    sensor_class = class_create(CLASS_NAME); // class_create retorna um ponteiro para a estrutura que a representa
    if(IS_ERR(sensor_class)){
        resul = PTR_ERR(sensor_class);
        pr_err("TEMP_SENSOR: falha ao criar classe modelo dispositivo\n");
        goto err_cdev;
    }

    // Parte Leo - define as permissoes do dispositivo
    sensor_class->devnode = temp_devnode;

    //registra o disp na classe
    sensor_device = device_create(sensor_class, NULL, sensor_dev, NULL, DEVICE_NAME);
    if(IS_ERR(sensor_device)){
        resul = PTR_ERR(sensor_device);
        pr_err("TEMP_SENSOR: falha ao registrar dispositivo\n");
        goto err_class;
    }

    //registra info no log kernel
    pr_info("TEMP_SENSOR: major=%u minor=%u \n", MAJOR(sensor_dev), MINOR(sensor_dev));
    pr_info("TEMP_SENSOR: /dev/%s criado\n",DEVICE_NAME);
    return 0;

    //tratamento de erro e liberacao dos recuruso
    err_class:
        class_destroy(sensor_class);
    err_cdev:
        cdev_del(&sensor_cdev);
    err_region:
        unregister_chrdev_region(sensor_dev,1);

    return resul;
}

/*
    remoção do dispositivo e liberar os recursos do reegistro
*/
static void temp_device_exit(void){
    //removeer o dispositivo registrado na classe
    device_destroy(sensor_class, sensor_dev);

    //remover classe
    class_destroy(sensor_class);

    //remover dispositivo de caracter do kernel
    cdev_del(&sensor_cdev);

    //liberar iidentificação major e minor
    unregister_chrdev_region(sensor_dev,1);

    pr_info("TEMP_SENSOR: dispositivo removido \n");
}




/*
 * temp_sensor_init:
 * Executa quando o modulo e carregado no kernel (insmod temp_sensor.ko).
 * Cria o arquivo /proc/temp_sensor.
 */
static int __init temp_sensor_init(void)
{
    int resul;

    //iniciar o trabalho periodico
    INIT_DELAYED_WORK(&sensor_work, temp_collect_work);

    // Parte Leo - permite leitura e escrita no proc por usuarios comuns
    proc_entry = proc_create(PROC_NAME, 0666, NULL, &temp_proc_ops);
    if (!proc_entry) {
        pr_err("temp_sensor: falha ao criar /proc/%s\n", PROC_NAME);
        return -ENOMEM;
    }

    //registrar interface /dev
    resul = temp_device_init();
    //se falhar
    if(resul < 0){
        proc_remove(proc_entry);
        proc_entry = NULL;
        return resul;
    }
    //regiao critica
    mutex_lock(&sensor_lock);
    //iniciar a coleta periodica
    collect_enabled = true;
    schedule_delayed_work(&sensor_work, msecs_to_jiffies(interval_ms));
    mutex_unlock(&sensor_lock);

    pr_info("temp_sensor: modulo carregado \n");
    return 0;
}

/*
 * temp_sensor_exit:
 * Executa quando o modulo e removido do kernel (rmmod temp_sensor).
 * Remove /proc/temp_sensor para nao deixar nada pendente no kernel.
 */
static void __exit temp_sensor_exit(void)
{

    //regiao critica
    mutex_lock(&sensor_lock);
    collect_enabled = false;
    mutex_unlock(&sensor_lock);
    // cancela a periodicidade
    cancel_delayed_work_sync(&sensor_work);

    //remover dev
    temp_device_exit();

    if (proc_entry) {
        proc_remove(proc_entry);
        proc_entry = NULL;
    }
    pr_info("temp_sensor: /proc/%s removido e modulo descarregado\n", PROC_NAME);
}

/* Registra as funcoes de entrada e saida do modulo */
module_init(temp_sensor_init);
module_exit(temp_sensor_exit);
