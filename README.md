# Sensor virtual de temperatura

Trabalho desenvolvido para a disciplina de Sistemas Operacionais, do curso de Ciência da Computação da UTFPR, câmpus Campo Mourão.

## Sobre o trabalho

Neste projeto, desenvolvemos um sensor virtual de temperatura em C, utilizando um módulo do kernel Linux. Nossa ideia foi simular o funcionamento de um sensor sem precisar de um dispositivo físico e permitir que o usuário consiga consultar e alterar seus parâmetros pelo terminal.

O sensor gera temperaturas automaticamente, mas também permite informar uma temperatura manualmente. Podemos configurar os limites mínimo e máximo, alterar o intervalo entre as coletas, consultar os alertas gerados e acompanhar as estatísticas de utilização.

Também desenvolvemos um cliente em C para facilitar a interação com o módulo e um script em Bash para testar o funcionamento do sistema.

## Integrantes

- Evellyn Cipriano
- Maria Eduarda Santos
- Leonardo Furlan Berton

## Organização do projeto

```text
modulo-so-temperatura/
├── src/
│   ├── client/
│   │   ├── Makefile
│   │   ├── resultado_testes.txt
│   │   └── temp_client.c
│   └── module/
│       ├── Makefile
│       ├── temp_sensor.c
│       └── temp_sensor_ioctl.h
├── tests/
│   ├── resultado_testes.txt
│   └── test_sensor.sh
├── .gitignore
├── README.md
└── resultado_testes.txt
```

Na pasta `src/module` fica o código do módulo, incluindo as operações do dispositivo e as definições dos comandos ioctl. A pasta `src/client` contém o programa utilizado para interagir com o sensor. Em `tests`, deixamos o script que automatiza os testes.

Os arquivos `resultado_testes.txt` são registros de execuções dos testes. Para obter um resultado atualizado, recomendamos executar o script novamente, conforme explicado mais adiante.

Ao compilar o projeto, também são criados arquivos como `temp_sensor.ko`, `temp_sensor.o`, `temp_sensor.mod.c`, `Module.symvers`, `modules.order` e o executável `temp_client`. Eles não precisam ser enviados ao GitHub, pois são gerados durante a compilação.

## Como executar

Realizamos os testes em uma máquina virtual com Debian 13 e kernel `6.12.121+deb13-amd64`. Recomendamos utilizar uma VM para testar o módulo, já que ele é executado diretamente no kernel do sistema. Outras versões do kernel podem exigir adaptações no código.

### 1. Instalar as dependências

No Debian, execute:

```bash
sudo apt update
sudo apt install build-essential linux-headers-$(uname -r) git kmod
```

Os cabeçalhos do kernel devem corresponder à versão em execução, que pode ser consultada com `uname -r`.

### 2. Baixar o projeto

```bash
git clone https://github.com/MariaSSant0s/modulo-so-temperatura.git
cd modulo-so-temperatura
```

Caso a versão final ainda esteja em uma branch diferente da padrão, selecione a branch de entrega antes de compilar. Se o projeto foi baixado em ZIP, basta extrair e entrar na pasta que contém `src` e `tests`.

Evite espaços e parênteses no caminho da pasta do projeto, pois tivemos problemas de compilação do módulo com esse tipo de caminho.

### 3. Compilar o módulo e o cliente

A partir da raiz do projeto, execute:

```bash
make -C src/module
make -C src/client
```

Após a compilação, teremos o arquivo `src/module/temp_sensor.ko` e o executável `src/client/temp_client`.

### 4. Carregar o módulo

```bash
sudo insmod src/module/temp_sensor.ko
```

Para verificar se o módulo foi carregado e se as interfaces foram criadas:

```bash
lsmod | grep temp_sensor
ls -l /proc/temp_sensor /dev/temp_sensor
cat /proc/temp_sensor
```

Se uma versão anterior do módulo já estiver carregada, feche o cliente e execute `sudo rmmod temp_sensor` antes de utilizar o `insmod` novamente.

### 5. Executar o cliente

```bash
./src/client/temp_client
```

O menu apresentado é:

```text
====================================
   SENSOR VIRTUAL DE TEMPERATURA
====================================
1. Consultar temperatura atual
2. Alterar temperatura simulada
3. Alterar limite minimo
4. Alterar limite maximo
5. Consultar total de alertas
6. Exibir estatisticas completas
7. Zerar estatisticas
8. Configurar intervalo de coleta
9. Consultar intervalo de coleta
0. Sair
```

O cliente pode ser executado sem `sudo`. Definimos as permissões das duas interfaces no próprio módulo para que qualquer usuário possa consultar e configurar o sensor, sem precisar alterar as permissões manualmente.

O uso de `sudo` continua necessário para carregar e remover o módulo, pois essas operações exigem privilégios administrativos no Linux. Como o sensor é compartilhado, todos os usuários podem alterar seus parâmetros e zerar suas estatísticas. Essa escolha foi feita para o nosso projeto acadêmico.

## Funcionamento do sensor

Quando o módulo é carregado, o sensor inicia com os seguintes valores:

| Parâmetro | Valor inicial |
| --- | --- |
| Temperatura | 25 °C |
| Limite mínimo | 10 °C |
| Limite máximo | 45 °C |
| Intervalo de coleta | 5000 ms (5 segundos) |

A cada coleta, o módulo gera uma temperatura entre 0 e 60 °C. O intervalo pode ser alterado para valores entre 100 e 60000 ms. Para alterações manuais, a faixa aceita é de -50 a 150 °C, e o limite mínimo deve ser sempre menor que o máximo.

Sempre que uma nova temperatura fica abaixo do limite mínimo ou acima do limite máximo, um alerta é contabilizado. Temperaturas iguais aos limites não geram alerta. Como a coleta continua ativa, uma temperatura informada manualmente pode ser substituída pela próxima leitura automática.

### Exemplo de utilização

Para observar a geração de alertas pelo cliente, podemos configurar o intervalo para `60000` ms pela opção 8, definir os limites em 10 e 45 °C pelas opções 3 e 4, zerar as estatísticas pela opção 7 e informar a temperatura de 60 °C pela opção 2. Consultando a opção 5 logo em seguida, antes da próxima coleta, devemos obter um alerta.

Para observar a coleta automática, alteramos o intervalo para `1000` ms pela opção 8 e consultamos a temperatura pela opção 1 algumas vezes. Como os valores são aleatórios, duas leituras consecutivas podem apresentar a mesma temperatura.

## Comunicação com o módulo

O sensor disponibiliza duas interfaces para comunicação entre o espaço de usuário e o kernel:

- `/proc/temp_sensor`: utilizada para consultar o estado completo do sensor, suas estatísticas e alterar parâmetros.
- `/dev/temp_sensor`: dispositivo de caracteres que permite consultar e configurar o sensor através das operações `open`, `release`, `read`, `write` e `ioctl`.

Além do cliente, podemos acessar as interfaces diretamente pelo terminal, sem `sudo` após o carregamento do módulo:

```bash
cat /proc/temp_sensor
cat /dev/temp_sensor

echo "interval 60000" > /proc/temp_sensor
echo "max 150" > /proc/temp_sensor
echo "min 10" > /proc/temp_sensor
echo "max 45" > /proc/temp_sensor
echo "temp 60" > /dev/temp_sensor
cat /proc/temp_sensor

echo "interval 1000" > /dev/temp_sensor
```

Os comandos `min`, `max`, `temp` e `interval` são aceitos nas duas interfaces. Para acompanhar o estado do sensor continuamente, podemos utilizar:

```bash
watch -n 1 cat /proc/temp_sensor
```

Pressione `Ctrl+C` para encerrar o monitoramento.

### Comandos ioctl

As definições são compartilhadas entre o módulo e o cliente através do arquivo `temp_sensor_ioctl.h`.

| Comando | Finalidade |
| --- | --- |
| `TEMP_GET_CURRENT` | Consultar a temperatura atual |
| `TEMP_RESET_STATS` | Zerar os contadores de utilização |
| `TEMP_GET_ALERTS` | Consultar a quantidade de alertas |
| `TEMP_SET_INTERVAL` | Configurar o intervalo de coleta |
| `TEMP_GET_INTERVAL` | Consultar o intervalo de coleta |

### Sincronização e coleta periódica

Como mais de um processo pode acessar o sensor ao mesmo tempo, utilizamos um mutex (`sensor_lock`) para proteger as informações compartilhadas, como a temperatura, os limites, o intervalo e os contadores.

Para gerar temperaturas periodicamente, utilizamos uma `delayed_work` do kernel. A cada execução, uma nova temperatura é gerada, os limites são verificados e a próxima coleta é agendada. Quando o intervalo é alterado, o agendamento também é atualizado.

Na remoção do módulo, desabilitamos e cancelamos a coleta antes de liberar os recursos. Também implementamos validações para impedir que comandos desconhecidos, temperaturas fora da faixa e limites inconsistentes alterem indevidamente o estado do sensor.

## Testes automatizados

Criamos o script `tests/test_sensor.sh` para facilitar a validação do projeto. Ele compara os resultados esperados com os resultados obtidos e verifica se as operações concorrentes foram contabilizadas corretamente.

Com o módulo carregado e o cliente compilado, execute na raiz do projeto:

```bash
set -o pipefail
sudo bash tests/test_sensor.sh 2>&1 | tee resultado_testes.txt
```

O script precisa de `sudo` porque o último teste descarrega e recarrega o módulo. Durante a execução, não deixe outros clientes ou comandos de monitoramento abertos, pois eles podem interferir nos contadores. Os testes alteram o estado do sensor e o teste final o reinicializa.

Os 23 testes estão organizados da seguinte forma:

| Testes | O que é verificado |
| --- | --- |
| 1 a 3 | Leitura, configuração de limites e entradas inválidas |
| 4 a 6 | Leituras e escritas concorrentes pelo `/proc` |
| 7 a 11 | Interface `/dev`, temperatura simulada, alertas e valores inválidos |
| 12 a 14 | Consulta de temperatura, alertas e reset via ioctl |
| 15 e 16 | Concorrência entre as interfaces e funcionamento do cliente |
| 17 a 19 | Configuração do intervalo, valores de fronteira e entradas inválidas |
| 20 a 22 | Coleta automática, reagendamento, alertas e reset durante a coleta |
| 23 | Remoção dos recursos e recarregamento do módulo |

Na execução realizada pelo grupo na VM Debian, obtivemos o seguinte resultado:

```text
Total de testes: 23
Testes aprovados: 23
Total de falhas: 0
```

Também testamos manualmente o cliente sem `sudo`, incluindo as opções de configuração e consulta do intervalo. Todos os cenários avaliados funcionaram corretamente.

## Remover o módulo

Primeiro, encerre o cliente pela opção 0 e feche outros processos que estejam utilizando o sensor. Depois execute:

```bash
sudo rmmod temp_sensor
```

Para confirmar a remoção:

```bash
lsmod | grep temp_sensor
ls -l /proc/temp_sensor /dev/temp_sensor
```

O módulo não deve mais aparecer na listagem e as duas interfaces devem estar ausentes. Isso é esperado.

Para limpar os arquivos gerados na compilação, execute:

```bash
make -C src/module clean
make -C src/client clean
```

## Considerações finais

Com este trabalho, conseguimos colocar em prática conceitos de Sistemas Operacionais, como comunicação entre o espaço de usuário e o kernel, gerenciamento de dispositivos, sincronização de acessos concorrentes e execução de tarefas periódicas. A implementação foi desenvolvida em conjunto e o histórico das contribuições está disponível no GitHub.

## Referências técnicas

- [The Linux Kernel Module Programming Guide](https://sysprog21.github.io/lkmpg/)
- [Linux Kernel Labs — Character device drivers](https://linux-kernel-labs.github.io/refs/heads/master/labs/device_drivers.html)
- [Documentação do kernel Linux](https://docs.kernel.org/)
