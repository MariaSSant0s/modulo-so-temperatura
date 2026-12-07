# modulo-so-temperatura

Módulo de kernel Linux que implementa um driver para um dispositivo virtual de **sensor de temperatura** (BCC5002 - Sistemas Operacionais - UTFPR).

## Estrutura
- `src/module/`: código do módulo do kernel, cabeçalho compartilhado e `Makefile`
- `src/user/`: aplicação em C em espaço de usuário para interação com o dispositivo
- `docs/`: documentação e relatório técnico
