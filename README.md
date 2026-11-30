# Mini htop em C

![Language](https://img.shields.io/badge/language-C-blue.svg)
![Platform](https://img.shields.io/badge/platform-Linux-lightgrey.svg)
![Concurrency](https://img.shields.io/badge/concurrency-POSIX%20Threads-orange.svg)

Monitor de recursos do sistema em tempo real para terminal Linux, inspirado no `htop` e desenvolvido em **C** puro.

> Projeto desenvolvido como trabalho final da disciplina de **Sistemas Operacionais**, aplicando leitura do sistema de arquivos do kernel, programação concorrente e sincronização de threads.

## Funcionalidades

* **CPU e Memória:** Barras de progresso e percentuais de uso em tempo real (com consumo de RAM em MB).
* **Processos Ativos:** Listagem contínua exibindo PID, nome do comando, estado e memória residente (RSS).
* **Interface Não-Bloqueante:** Atualização fluida do terminal sem travamentos durante a coleta de dados.

## Visão Técnica

O programa obtém as métricas diretamente do sistema de arquivos virtual do kernel Linux (`/proc/stat`, `/proc/meminfo` e `/proc/<PID>/stat`), sem depender de bibliotecas externas de monitoramento. 

Para evitar que a leitura de arquivos em `/proc` trave a renderização no terminal, a execução é dividida usando **threads**: uma thread coleta os dados a cada `1s`, enquanto outra desenha a interface a cada `0.5s`. O acesso à estrutura compartilhada entre elas é protegido por exclusão mútua (`mutex`) para evitar *race conditions*.

## Como Compilar e Executar

**Pré-requisitos:** Linux e compilador `gcc` com suporte a `pthread`.

```bash
# Clonar o repositório
git clone [https://github.com/seu-usuario/mini-htop-c.git](https://github.com/seu-usuario/mini-htop-c.git)
cd mini-htop-c

# Compilar
gcc mini_htop.c -o mini_htop -pthread

# Executar (pressione Ctrl + C para sair)
./mini_htop
```

## Exemplo de Saída

```text
=== MINI HTOP EM C (Pressione Ctrl+C para sair) ===
CPU [|||||               ] 23.4%
MEM [||||||||||          ] 52.1%
Memoria: 8340 MB / 16000 MB

PID   | COMMAND      | STATE | MEM (MB)
2314  | firefox      | S     | 1020
1893  | gnome-shell  | S     | 412
4120  | code         | S     | 305
```

## Limitações e Melhorias Futuras

* **Ordenação por consumo de RAM:** Por definição de escopo, os processos exibidos correspondem à ordem de leitura dos diretórios em `/proc` (amostragem arbitrária), não refletindo necessariamente os processos com maior consumo de memória. Como evolução, planeja-se ordenar a lista pelo campo RSS (via `qsort`) antes da exibição.
