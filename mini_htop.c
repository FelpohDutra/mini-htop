//Compilar: gcc mini_htop.c -o mini_htop -pthread

#include <stdio.h>    
#include <stdlib.h>    
#include <string.h>
#include <unistd.h>     // Chamadas POSIX (sleep, usleep, sysconf)
#include <pthread.h>
#include <dirent.h>     // Leitura de diretórios (opendir, readdir)
#include <ctype.h>      // Verificação de tipos de caracteres (isdigit)

// Define o número de processos no programa
#define MAX_PROCS 15


//Representa as informações de um processo
typedef struct {
    int pid;            // Process ID
    char nome[64];      // Nome do processo
    char estado;        // Estado (R = Running, S = Sleeping, etc.)
    long rss;           // Resident Set Size: RAM usada
} InfoProcesso;

//Estrutura global compartilhada entre todas as threads.
typedef struct {
    double uso_cpu;                 // uso da CPU (%)
    long mem_total;                 // Memória RAM total em MB
    long mem_disponivel;            // Memória RAM disponível em MB
    InfoProcesso procs[MAX_PROCS];  // Vetor de processos
    int qtd_procs;                  // Quantidade de processos no vetor
    pthread_mutex_t lock;           // Mutex (trava) que protege o acesso a struct
} StatusSistema;

//estatísticas do sistema global
StatusSistema status;

// controle do loop principal das threads (1 = executando, 0 = encerrar)
int rodando = 1;

/*
Calcula o uso da CPU comparando dois momentos.
O arquivo virtual /proc/stat tem os contadores acumulados de ticks da CPU desde o boot (user, kernel, tempo ociso, espera de entrada e saida, etc.).
ocioso_ant  - Ponteiro de tempo ocioso no momento salvo anterior
total_ant - Ponteiro de tempo total na momento salvo anterior
 */
void atualizar_uso_cpu(unsigned long long *ocioso_ant, unsigned long long *total_ant) {
    // Abre o arquivo do proc com as medidas acumuladas da CPU
    FILE *fp = fopen("/proc/stat", "r");
    if (!fp) return;

    char linha[256];
    // Le a primeira linha do arquivo, que possue todos os contadores acumulados  ("cpu ...")
    fgets(linha, sizeof(linha), fp);
    fclose(fp); // Fecha o arquivo para nao travar o codigo

    //Variáveis para salvar os acumulados da CPU
    unsigned long long user, nice, system, idle, iowait, irq, softirq, steal;
    sscanf(linha, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
           &user, &nice, &system, &idle, &iowait, &irq, &softirq, &steal);

    // Soma o tempo ocioso com o tempo esperando operações de disco
    unsigned long long tempo_ocioso = idle + iowait;
    // Soma todos os tempos para obter o total de ciclos
    unsigned long long tempo_total = user + nice + system + tempo_ocioso + irq + softirq + steal;

    // Calcula a diferença entre a leitura atual e a leitura de 1 segundo atrás
    unsigned long long diff_total = tempo_total - *total_ant;
    unsigned long long diff_ocioso = tempo_ocioso - *ocioso_ant;

    // Evita divisão por zero na primeira iteração ou caso não haja variação
    if (diff_total > 0) {
        // Calculo feito antes da trava para manter o mutex travado pelo menor tempo possivel
        double cpu_calculada = (1.0 - ((double)diff_ocioso / diff_total)) * 100.0;

        // trava
        pthread_mutex_lock(&status.lock);
        status.uso_cpu = cpu_calculada;
        pthread_mutex_unlock(&status.lock);
    }

    // Atualiza os valores anteriores
    *total_ant = tempo_total;
    *ocioso_ant = tempo_ocioso;
}


//Objetivo: Le o consumo de memória RAM do sistema através de /proc/meminfo.
void atualizar_uso_mem() {
    FILE *fp = fopen("/proc/meminfo", "r");
    if (!fp) return;

    char linha[256];
    long total = 0, disponivel = 0;

    // Itera entra as linhas do arquivo procurando MemTotal e MemAvailable
    while (fgets(linha, sizeof(linha), fp)) {
        if (sscanf(linha, "MemTotal: %ld kB", &total) == 1) continue;
        if (sscanf(linha, "MemAvailable: %ld kB", &disponivel) == 1) break;
    }
    fclose(fp);

    // trava antes de atualizar as variaveis compartilhadas de memoria
    pthread_mutex_lock(&status.lock);
    status.mem_total = total / 1024;            // Converte de kB para MB
    status.mem_disponivel = disponivel / 1024;  // Converte de kB para MB
    pthread_mutex_unlock(&status.lock);
}

/**
Passa entre as pastas no diretório /proc para pegar os dados dos processos
Todas as leitura no disco sao feitas usando um vetor (procs_temp).
O mutex só é travado no final para copiar os dados (memcpy), evitando que a thread da ui fique bloqueada
esperando a leitura de arquivos.
 */
void atualizar_processos() {
    DIR *dir = opendir("/proc");
    if (!dir) return;

    struct dirent *entry;
    InfoProcesso procs_temp[MAX_PROCS]; // Vetor temporário (seguro pra thread por ser privado)
    int cont = 0;

    // Itera sobre todas as entradas dentro de /proc ate chegar em MAX_PROCS
    while ((entry = readdir(dir)) != NULL && cont < MAX_PROCS) {
        // diretorios que começam com numeros representam os PIDs
        if (!isdigit((*entry).d_name[0])) continue;

        // Monta o caminho para o arquivo de status do processo: /proc/<PID>/stat
        char caminho[256];
        snprintf(caminho, sizeof(caminho), "/proc/%s/stat", (*entry).d_name);

        FILE *fp = fopen(caminho, "r");
        if (fp) {
            int pid;
            char comm[64], state;
            long rss;

            /**
- Faz o parse do arquivo /proc/<PID>/stat:
- %d       -> 1º campo: PID
- (%[^)])  -> 2º campo: Nome do comando entre parenteses (ex: (systemd))
- %c       -> 3º campo: Estado (R, S, D, Z, T)
- %*s      -> pula qualquer sequencia de caracteres ate o proximo espaço (4º ao 23º)
- %ld      -> 24º campo: RSS (num de paginas de memoria fisica usada)
             */
            if (fscanf(fp, "%d (%[^)]) %c %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %ld",
                       &pid, comm, &state, &rss) == 4) {
                procs_temp[cont].pid = pid;
                strncpy(procs_temp[cont].nome, comm, 63);
                procs_temp[cont].nome[63] = '\0'; // Garante terminação nula da string
                procs_temp[cont].estado = state;

                // Converte paginas de memoria para Megabytes usando o tamanho de pagina do SO
                procs_temp[cont].rss = (rss * sysconf(_SC_PAGESIZE)) / (1024 * 1024);
                cont++;
            }
            fclose(fp);
        }
    }
    closedir(dir);

    // trava parar copiar as variaveis locais para a estrutura geral
    pthread_mutex_lock(&status.lock);
    memcpy(status.procs, procs_temp, sizeof(procs_temp));
    status.qtd_procs = cont;
    pthread_mutex_unlock(&status.lock);
}

/**
Executa em segundo plano pegando as metricas do S.O a cada 1 segundo.
 */
void* thread_coletora(void* arg) {
    unsigned long long ocioso_ant = 0, total_ant = 0;

    while (rodando) {
        atualizar_uso_cpu(&ocioso_ant, &total_ant);
        atualizar_uso_mem();
        atualizar_processos();

        // Suspende apenas essa thread por 1 segundo; a thread de UI continua livre
        sleep(1);
    }
    return NULL;
}

//Mostra no terminal uma barra de progresso.
void desenhar_barra(const char* rotulo, double porcentagem) {
    int largura = 30; // Largura total da barra em caracteres
    int preenchido = (int)((porcentagem / 100.0) * largura);

    printf("%-5s [", rotulo);
    for (int i = 0; i < largura; i++) {
        if (i < preenchido) printf("|");
        else printf(" ");
    }
    printf("] %5.1f%%\n", porcentagem);
}

/*
Le os dados na estrutura geral e desenha o painel no terminal a cada 0,5s
Nao precisa esperar as leituras de arquivo da thread coletora.
 */
void* thread_ui(void* arg) {
    while (rodando) {
        // Sequencia de escape ANSI:
        // \033[H -> Move o cursor para a posição inicial (linha 1, coluna 1)
        // \033[J -> Limpa a tela a partir do cursor até o final
        printf("\033[H\033[J");

        // trava para para garantir uma leitura consistente dos dados,
        // evitando ler valores nao atualizados completamente pela thread coletora.
        pthread_mutex_lock(&status.lock);

        double cpu = status.uso_cpu;
        long mem_tot = status.mem_total;
        long mem_usada = mem_tot - status.mem_disponivel;
        double perc_mem = (mem_tot > 0) ? ((double)mem_usada / mem_tot) * 100.0 : 0.0;

        printf("=== MINI HTOP EM C (Pressione Ctrl+C para sair) ===\n\n");
        desenhar_barra("CPU", cpu);
        desenhar_barra("MEM", perc_mem);
        printf("Memoria: %ld MB / %ld MB\n\n", mem_usada, mem_tot);

        // Cabeçalho da tabela de processos
        printf("%-8s %-20s %-8s %-10s\n", "PID", "COMMAND", "STATE", "MEM (MB)");
        printf("------------------------------------------------\n");

        // Lista cada processo armazenado na estrutura compartilhada
        for (int i = 0; i < status.qtd_procs; i++) {
            printf("%-8d %-20.20s %-8c %-10ld\n",
                   status.procs[i].pid,
                   status.procs[i].nome,
                   status.procs[i].estado,
                   status.procs[i].rss);
        }

        pthread_mutex_unlock(&status.lock);

        // Aguarda 0,5 segundos antes do proximo refresh de tela
        usleep(500000);
    }
    return NULL;
}

/**
Inicializa as threads e aguarda seus respectivos terminos.
 */
int main() {
    pthread_t tid_coletora, tid_ui;

    // Inicializa o mutex com os atributos padrao antes de criar as threads
    if (pthread_mutex_init(&status.lock, NULL) != 0) {
        perror("Erro ao inicializar o mutex");
        return 1;
    }

    // Cria e inicia paralelamente a thread coletora e a thread de ui
    if (pthread_create(&tid_coletora, NULL, thread_coletora, NULL) != 0) {
        perror("Erro ao criar thread_coletora");
        return 1;
    }

    if (pthread_create(&tid_ui, NULL, thread_ui, NULL) != 0) {
        perror("Erro ao criar thread_ui");
        return 1;
    }

    // Bloqueia a thread main ate que as duas threads filhas finalizem sua execução
    pthread_join(tid_coletora, NULL);
    pthread_join(tid_ui, NULL);

    // Libera os recursos alocados pelo mutex antes de encerrar o programa
    pthread_mutex_destroy(&status.lock);

    return 0;
}