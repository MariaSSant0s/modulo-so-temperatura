#!/bin/bash

# Parte Leo - Testes automatizados do sensor virtual de temperatura
# Executar na VM Debian, com o modulo carregado e o cliente compilado.
# Os testes alteram a temperatura, os limites e as estatisticas do sensor.
# O teste final descarrega e recarrega o modulo; execute apenas na VM de testes.
export LC_ALL=C
PROC=/proc/temp_sensor
DEV=/dev/temp_sensor
CLIENT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)/../src/client/temp_client"
falhas=0
aprovados=0

if [[ $EUID -ne 0 ]]; then
    echo 'ERRO: Execute com sudo.'; exit 1
fi
if [[ ! -r $PROC || ! -w $PROC || ! -c $DEV || ! -r $DEV || ! -w $DEV ]]; then
    echo 'ERRO: Modulo nao carregado ou interfaces inacessiveis.'; exit 1
fi
if [[ ! -x $CLIENT ]]; then
    echo 'ERRO: Compile o cliente em src/client antes dos testes.'; exit 1
fi

# Extrai um campo de uma fotografia das estatisticas.
campo() { awk -v chave="$2:" '$1 == chave {print $2}' <<< "$1"; }
# Confere a diferenca entre dois contadores numericos.
delta() {
    local a b
    a=$(campo "$1" "$3"); b=$(campo "$2" "$3")
    [[ $a =~ ^[0-9]+$ && $b =~ ^[0-9]+$ ]] && (( b - a == $4 ))
}
# Envia comandos completos para uma das interfaces.
enviar() { printf '%s\n' "$2" > "$1"; }
# Verifica a rejeicao de uma entrada invalida.
rejeitar() { ! enviar "$1" "$2" 2>/dev/null; }
# Executa o cliente com entradas automaticas e limite de tempo.
cliente() { printf '%s\n' "$@" | timeout 10 "$CLIENT" 2>&1; }
# Verifica todos os processos concorrentes, nao apenas o ultimo.
aguardar() {
    local pid erro=0
    for pid in "$@"; do wait "$pid" || erro=1; done
    return "$erro"
}
# Registra exatamente um resultado por teste.
executar() {
    local numero=$1 descricao=$2 funcao=$3
    printf '\nTeste %s - %s\n' "$numero" "$descricao"
    if "$funcao"; then
        echo 'PASSOU: Resultado esperado confirmado.'
        aprovados=$((aprovados + 1))
    else
        echo 'FALHOU: Resultado diferente do esperado.'
        falhas=$((falhas + 1))
    fi
}

# Prepara limites validos independentemente do estado anterior.
# Primeiro amplia a faixa para permitir qualquer limite de teste.
enviar "$PROC" 'max 150' && enviar "$PROC" 'min -50' &&
enviar "$PROC" 'max 50' && enviar "$PROC" 'min 10' &&
enviar "$PROC" 'temp 25' || { echo 'ERRO: Preparacao do sensor falhou.'; exit 1; }

teste1() {
    local estado
    estado=$(cat "$PROC") || return 1
    echo "$estado"
    [[ $(campo "$estado" temperatura_atual_c) == 25 && $(campo "$estado" limite_min_c) == 10 && $(campo "$estado" limite_max_c) == 50 ]]
}
# Teste de escritas validas.
teste2() {
    local antes depois
    antes=$(cat "$PROC") && enviar "$PROC" 'max 50' && enviar "$PROC" 'min 15' && depois=$(cat "$PROC") || return 1
    [[ $(campo "$depois" limite_min_c) == 15 && $(campo "$depois" limite_max_c) == 50 ]] && delta "$antes" "$depois" escritas_proc 2
}
# Teste de entradas invalidas e preservacao do estado.
teste3() {
    local antes depois chave
    antes=$(cat "$PROC") || return 1
    rejeitar "$PROC" 'min 60' && rejeitar "$PROC" 'max 5' && rejeitar "$PROC" 'teste 30' || return 1
    depois=$(cat "$PROC") || return 1
    for chave in temperatura_atual_c limite_min_c limite_max_c escritas_proc total_alertas; do
        [[ $(campo "$antes" "$chave") == "$(campo "$depois" "$chave")" ]] || return 1
    done
}
# Teste de leituras concorrentes.
teste4() {
    local antes depois i pids=()
    antes=$(cat "$PROC") || return 1
    for ((i=0;i<100;i++)); do cat "$PROC" >/dev/null & pids+=("$!"); done
    aguardar "${pids[@]}" || return 1
    depois=$(cat "$PROC") || return 1
    echo "Leituras antes: $(campo "$antes" leituras_proc) | depois: $(campo "$depois" leituras_proc)"
    delta "$antes" "$depois" leituras_proc 101
}
# Teste de escritas concorrentes.
teste5() {
    local antes depois i pids=()
    antes=$(cat "$PROC") || return 1
    for ((i=0;i<100;i++)); do enviar "$PROC" 'min 20' & pids+=("$!"); done
    aguardar "${pids[@]}" || return 1
    depois=$(cat "$PROC") || return 1
    delta "$antes" "$depois" escritas_proc 100 && [[ $(campo "$depois" limite_min_c) == 20 ]]
}
# Teste de leituras e escritas simultaneas.
teste6() {
    local antes depois i pids=()
    antes=$(cat "$PROC") || return 1
    for ((i=0;i<100;i++)); do
        cat "$PROC" >/dev/null & pids+=("$!")
        enviar "$PROC" 'min 22' & pids+=("$!")
    done
    aguardar "${pids[@]}" || return 1
    depois=$(cat "$PROC") || return 1
    delta "$antes" "$depois" leituras_proc 101 && delta "$antes" "$depois" escritas_proc 100 && [[ $(campo "$depois" limite_min_c) == 22 ]]
}
# Leitura do dispositivo e contadores de abertura, leitura e fechamento.
teste7() {
    local antes depois valor
    antes=$(cat "$PROC") && valor=$(timeout 10 cat "$DEV") && depois=$(cat "$PROC") || return 1
    [[ $valor == "$(campo "$antes" temperatura_atual_c)" ]] && delta "$antes" "$depois" abertura_dev 1 && delta "$antes" "$depois" liberacoes_dev 1 && delta "$antes" "$depois" leituras_dev 1
}
# Escrita de limites pelo dispositivo.
teste8() {
    local antes depois
    antes=$(cat "$PROC") && enviar "$DEV" 'max 55' && enviar "$DEV" 'min 15' && depois=$(cat "$PROC") || return 1
    [[ $(campo "$depois" limite_min_c) == 15 && $(campo "$depois" limite_max_c) == 55 ]] && delta "$antes" "$depois" escritas_dev 2
}
# Temperatura simulada pelas duas interfaces.
teste9() {
    local estado valor
    enviar "$PROC" 'temp 30' && valor=$(timeout 10 cat "$DEV") && [[ $valor == 30 ]] && enviar "$DEV" 'temp 35' && estado=$(cat "$PROC") && [[ $(campo "$estado" temperatura_atual_c) == 35 ]]
}
# Alertas acima, abaixo e dentro dos limites.
teste10() {
    local antes meio depois
    antes=$(cat "$PROC") && enviar "$PROC" 'temp 60' && enviar "$DEV" 'temp 5' && meio=$(cat "$PROC") && enviar "$DEV" 'temp 35' && depois=$(cat "$PROC") || return 1
    delta "$antes" "$meio" total_alertas 2 && delta "$meio" "$depois" total_alertas 0
}
# Temperaturas invalidas nao podem alterar estado nem contadores de escrita.
teste11() {
    local antes depois chave
    antes=$(cat "$PROC") || return 1
    rejeitar "$PROC" 'temp 200' && rejeitar "$DEV" 'temp -60' && rejeitar "$DEV" 'temp abc' && rejeitar "$PROC" 'temp' || return 1
    depois=$(cat "$PROC") || return 1
    for chave in temperatura_atual_c limite_min_c limite_max_c total_alertas escritas_proc escritas_dev; do
        [[ $(campo "$antes" "$chave") == "$(campo "$depois" "$chave")" ]] || return 1
    done
}
# TEMP_GET_CURRENT: utiliza o ioctl real atraves do cliente existente.
teste12() {
    local antes depois saida
    antes=$(cat "$PROC") && saida=$(cliente 1 0) && depois=$(cat "$PROC") || return 1
    grep -Fq "Temperatura atual: $(campo "$antes" temperatura_atual_c) C" <<< "$saida" && delta "$antes" "$depois" consultas_ioctl 1
}
# TEMP_GET_ALERTS: compara o retorno do ioctl com /proc.
teste13() {
    local antes depois saida
    antes=$(cat "$PROC") && saida=$(cliente 5 0) && depois=$(cat "$PROC") || return 1
    grep -Fq "Total de alertas: $(campo "$antes" total_alertas)" <<< "$saida" && delta "$antes" "$depois" consultas_ioctl 1
}
# TEMP_RESET_STATS: preserva temperatura e limites.
teste14() {
    local antes depois saida chave
    antes=$(cat "$PROC") && saida=$(cliente 7 0) && depois=$(cat "$PROC") || return 1
    grep -Fq 'Estatisticas zeradas.' <<< "$saida" || return 1
    for chave in escritas_proc total_alertas abertura_dev leituras_dev escritas_dev consultas_ioctl; do
        [[ $(campo "$depois" "$chave") == 0 ]] || return 1
    done
    [[ $(campo "$depois" leituras_proc) == 1 && $(campo "$depois" liberacoes_dev) == 1 ]] || return 1
    for chave in temperatura_atual_c limite_min_c limite_max_c; do
        [[ $(campo "$antes" "$chave") == "$(campo "$depois" "$chave")" ]] || return 1
    done
}
# Concorrencia entre /proc e /dev: 400 operacoes, com temperatura estavel.
teste15() {
    local antes depois i pids=()
    antes=$(cat "$PROC") || return 1
    for ((i=0;i<100;i++)); do
        cat "$PROC" >/dev/null & pids+=("$!")
        cat "$DEV" >/dev/null & pids+=("$!")
        enviar "$PROC" 'min 20' & pids+=("$!")
        enviar "$DEV" 'max 55' & pids+=("$!")
    done
    aguardar "${pids[@]}" || return 1
    depois=$(cat "$PROC") || return 1
    delta "$antes" "$depois" leituras_proc 101 && delta "$antes" "$depois" escritas_proc 100 && delta "$antes" "$depois" leituras_dev 100 && delta "$antes" "$depois" escritas_dev 100 && delta "$antes" "$depois" abertura_dev 200 && delta "$antes" "$depois" liberacoes_dev 200 && [[ $(campo "$depois" limite_min_c) == 20 && $(campo "$depois" limite_max_c) == 55 ]]
}
# Cliente interativo: entradas validas, invalidas, estatisticas e saida.
teste16() {
    local antes depois saida
    antes=$(cat "$PROC") || return 1
    saida=$(cliente 3 15 4 50 2 60 1 5 2 200 3 80 4 5 2 abc 9 6 0) || return 1
    depois=$(cat "$PROC") || return 1
    grep -Fq 'Temperatura atual: 60 C' <<< "$saida" &&
    grep -Fq 'Entrada invalida ou encerrada.' <<< "$saida" &&
    grep -Fq 'Opcao invalida.' <<< "$saida" &&
    [[ $(grep -Fc 'Alteracao realizada com sucesso.' <<< "$saida") == 3 && $(grep -Fc 'Comando rejeitado' <<< "$saida") == 3 ]] &&
    grep -Fq 'temperatura_atual_c: 60' <<< "$saida" &&
    [[ $(campo "$depois" temperatura_atual_c) == 60 && $(campo "$depois" limite_min_c) == 15 && $(campo "$depois" limite_max_c) == 50 ]] &&
    delta "$antes" "$depois" total_alertas 1 && delta "$antes" "$depois" escritas_dev 3 && delta "$antes" "$depois" consultas_ioctl 2
}

# Teste de finalizacao: verifica a remocao dos recursos e a reinicializacao.
# Executado por ultimo porque descarregar o modulo apaga o estado do sensor.
teste17() {
    local ko="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)/../src/module/temp_sensor.ko"
    local sysmod=/sys/module/temp_sensor
    local classe=/sys/class/temp_sensor
    local erro=0 i estado chave esperado obtido

    # Nao descarrega se nao houver um arquivo disponivel para recarregar.
    if [[ ! -f $ko ]]; then
        echo "ERRO: Arquivo $ko nao encontrado. Compile com make -C src/module."
        return 1
    fi
    if [[ ! -d $sysmod || ! -d $classe || ! -c $DEV || ! -e $PROC ]] ||
       ! awk '$2 == "temp_sensor" {achou=1} END {exit !achou}' /proc/devices; then
        echo 'ERRO: Recursos iniciais do modulo incompletos.'
        return 1
    fi

    echo 'Descarregando o modulo com rmmod (sem forcar)...'
    if ! rmmod temp_sensor; then
        echo 'FALHOU: Nao foi possivel descarregar o modulo.'
        return 1
    fi

    # Aguarda a remocao do arquivo /dev pelo gerenciador de dispositivos.
    for ((i=0;i<50;i++)); do
        [[ ! -e $DEV && ! -L $DEV ]] && break
        sleep 0.1
    done
    for chave in "$PROC" "$DEV" "$sysmod" "$classe"; do
        if [[ ! -e $chave && ! -L $chave ]]; then
            echo "OK: $chave removido (esperado: ausente)."
        else
            echo "ERRO: $chave ainda existe (esperado: ausente)."
            erro=1
        fi
    done
    if awk '$2 == "temp_sensor" {achou=1} END {exit !achou}' /proc/devices; then
        echo 'ERRO: Registro do dispositivo ainda presente em /proc/devices.'
        erro=1
    else
        echo 'OK: Registro do dispositivo removido de /proc/devices.'
    fi

    # Recarrega mesmo se alguma verificacao de remocao tiver falhado.
    echo 'Recarregando o modulo com insmod...'
    if ! insmod "$ko"; then
        echo "ERRO: Falha ao recarregar. Tente: sudo insmod '$ko'"
        return 1
    fi
    for ((i=0;i<50;i++)); do
        [[ -c $DEV ]] && break
        sleep 0.1
    done
    for chave in "$PROC" "$sysmod" "$classe"; do
        if [[ -e $chave ]]; then
            echo "OK: $chave recriado."
        else
            echo "ERRO: $chave nao foi recriado."
            erro=1
        fi
    done
    if [[ -c $DEV ]]; then
        echo "OK: $DEV recriado como dispositivo de caracteres."
    else
        echo "ERRO: $DEV ausente ou com tipo incorreto."
        erro=1
    fi
    if awk '$2 == "temp_sensor" {achou=1} END {exit !achou}' /proc/devices; then
        echo 'OK: Registro do dispositivo recriado em /proc/devices.'
    else
        echo 'ERRO: Registro do dispositivo nao foi recriado.'
        erro=1
    fi

    # A primeira leitura de /proc incrementa apenas leituras_proc.
    estado=$(cat "$PROC") || return 1
    for chave in temperatura_atual_c limite_min_c limite_max_c leituras_proc escritas_proc total_alertas abertura_dev liberacoes_dev leituras_dev escritas_dev consultas_ioctl; do
        case "$chave" in
            temperatura_atual_c) esperado=25 ;;
            limite_min_c) esperado=10 ;;
            limite_max_c) esperado=45 ;;
            leituras_proc) esperado=1 ;;
            *) esperado=0 ;;
        esac
        obtido=$(campo "$estado" "$chave")
        if [[ $obtido == "$esperado" ]]; then
            echo "OK: $chave | esperado: $esperado | obtido: $obtido"
        else
            echo "ERRO: $chave | esperado: $esperado | obtido: ${obtido:-ausente}"
            erro=1
        fi
    done
    # Confirma que o dispositivo recriado pode ser utilizado novamente.
    if [[ $(timeout 10 cat "$DEV") == 25 ]]; then
        echo 'OK: Leitura pelo /dev apos recarregamento: 25 C.'
    else
        echo 'ERRO: Leitura pelo /dev apos recarregamento falhou.'
        erro=1
    fi
    return "$erro"
}

echo 'TESTES DO SENSOR VIRTUAL DE TEMPERATURA'
executar 1 'Leitura do sensor' teste1
executar 2 'Escrita de limites validos' teste2
executar 3 'Entradas invalidas' teste3
executar 4 'Leituras concorrentes' teste4
executar 5 'Escritas concorrentes' teste5
executar 6 'Leituras e escritas simultaneas' teste6
executar 7 'Leitura pela interface /dev' teste7
executar 8 'Escrita pela interface /dev' teste8
executar 9 'Temperatura simulada' teste9
executar 10 'Geracao e contabilizacao de alertas' teste10
executar 11 'Temperaturas invalidas' teste11
executar 12 'Consulta de temperatura via ioctl' teste12
executar 13 'Consulta de alertas via ioctl' teste13
executar 14 'Reset de estatisticas via ioctl' teste14
executar 15 'Concorrencia entre /proc e /dev' teste15
executar 16 'Funcionamento do cliente em C' teste16
executar 17 'Remocao dos recursos e recarregamento do modulo' teste17

# Resultado final dos testes.
printf '\n====================================\nRESULTADO FINAL\n====================================\n'
echo 'Total de testes: 17'
echo "Testes aprovados: $aprovados"
echo "Total de falhas: $falhas"
if [[ $falhas -eq 0 ]]; then
    echo 'Nenhuma falha detectada nos testes avaliados!'
    exit 0
else
    echo 'Foram encontradas falhas nos testes!'
    exit 1
fi
