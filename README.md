<div align="center">

# Mandelbrot Multithreading

**Análise comparativa de desempenho entre execução sequencial e multithreading no cálculo do Conjunto de Mandelbrot em C++17**

![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white)
![CMake](https://img.shields.io/badge/CMake-%E2%89%A5%203.16-064F8C?logo=cmake&logoColor=white)
![Python](https://img.shields.io/badge/Python-an%C3%A1lise%20de%20dados-3776AB?logo=python&logoColor=white)
![Threads](https://img.shields.io/badge/std%3A%3Athread-std%3A%3Aatomic-8A2BE2)
![Licença](https://img.shields.io/badge/licen%C3%A7a-Apache%202.0-green)

<img src="results/mandelbrot.jpg" alt="Conjunto de Mandelbrot renderizado em 1920x1080 com 2000 iterações" width="760">

*Conjunto de Mandelbrot renderizado pelo próprio programa: 1920×1080 pixels, até 2000 iterações por ponto.*

</div>

---

## Sumário

- [Sobre o projeto](#sobre-o-projeto)
- [Destaques](#destaques)
- [Como funciona](#como-funciona)
- [Tecnologias](#tecnologias)
- [Estrutura do repositório](#estrutura-do-repositório)
- [Como compilar e executar](#como-compilar-e-executar)
- [Opções de linha de comando](#opções-de-linha-de-comando)
- [Testes automatizados](#testes-automatizados)
- [Análise dos dados com Python](#análise-dos-dados-com-python)
- [Resultados](#resultados)
- [Metodologia de medição](#metodologia-de-medição)
- [Por que o ganho não é linear?](#por-que-o-ganho-não-é-linear)
- [Contexto acadêmico e autores](#contexto-acadêmico-e-autores)
- [Licença](#licença)
- [Referências](#referências)

---

## Sobre o projeto

Processadores modernos têm vários núcleos, mas um programa escrito de forma sequencial usa apenas um por vez. Este projeto investiga, **na prática e com números**, quanto de desempenho se ganha ao dividir uma tarefa pesada entre várias threads, e por que esse ganho nunca é perfeito.

Para isso, o programa calcula o **Conjunto de Mandelbrot** de duas formas:

1. **Sequencial**: uma única thread percorre a imagem linha por linha.
2. **Concorrente**: *N* threads (`std::thread`) disputam as linhas da imagem por meio de um contador atômico.

Em seguida, ele mede tempo, *speedup* e eficiência para 1, 2, 4, 8... threads (até o limite de threads lógicas da máquina), **verifica que o resultado paralelo é idêntico ao sequencial** via checksum e exporta tudo em CSV para análise.

### Por que o Mandelbrot?

Para cada ponto `c` do plano complexo, itera-se `z(n+1) = z(n)² + c`, partindo de `z(0) = 0`, e conta-se quantas iterações são necessárias até que `|z| > 2` (ou até atingir `MAX_ITER`). Esse problema é ideal para estudar concorrência porque:

- **É embaraçosamente paralelo:** cada pixel é independente dos demais, sem dependência de dados.
- **Tem carga irregular:** pontos dentro do conjunto exigem as 2000 iterações; pontos distantes escapam em poucas. Isso torna o **balanceamento de carga** o fator decisivo para a eficiência.
- **É um benchmark clássico:** milhões de operações em ponto flutuante independentes, bom para estressar CPUs.

---

## Destaques

- **Distribuição dinâmica de trabalho:** as threads pegam a próxima linha livre com `fetch_add` em um `std::atomic<int>`, **sem mutex**.
- **Verificação de correção em toda execução:** checksum **FNV-1a de 64 bits** da imagem paralela comparado com o da referência sequencial.
- **Medição cuidadosa:** relógio monotônico (`steady_clock`), aquecimento (*warmup*), 5 repetições por configuração e estatísticas (média, desvio padrão, mínimo e máximo).
- **Comparação entre máquinas:** a flag `--hardware` rotula cada CSV, e o script de análise em Python compara os processadores com médias, gráficos de barras e matriz de correlação.
- **Exportação de imagem sem dependências:** BMP 24 bits gerado à mão, com paleta LUT de 256 cores, determinístico bit a bit entre hardwares e quantidades de threads.
- **Zero dependências externas:** só C++17 e biblioteca padrão. Código *header-only* para o núcleo.
- **Suíte de testes** integrada ao CTest (9 casos).

---

## Como funciona

### Núcleo de cálculo (compartilhado)

As duas versões usam exatamente as mesmas funções puras. A única diferença é **como as linhas são distribuídas**.

```cpp
inline uint16_t mandelbrotPoint(double cr, double ci, int maxIter) {
    double zr = 0.0, zi = 0.0;
    int n = 0;
    while (n < maxIter && (zr * zr + zi * zi) <= 4.0) {
        const double tmp = zr * zr - zi * zi + cr;
        zi = 2.0 * zr * zi + ci;
        zr = tmp;
        ++n;
    }
    return static_cast<uint16_t>(n);
}
```

A imagem é um `std::vector<uint16_t>` com um valor (nº de iterações) por pixel. O domínio complexo é calculado por um *viewport* proporcional centrado em `(-0.6, 0.0)`, o que evita distorção horizontal:

| Parâmetro | Valor padrão |
| :--- | :--- |
| Resolução | 1920 × 1080 (16:9) |
| `MAX_ITER` | 2000 |
| Eixo real (Re) | [-2,3778; 1,1778] |
| Eixo imaginário (Im) | [-1,0; 1,0] |
| Execuções por configuração | 5 |

### Versão sequencial

```cpp
for (int y = 0; y < cfg.height; ++y)
    computeRow(y, img, cfg);
```

### Versão concorrente

```cpp
std::atomic<int> nextRow{0};

auto worker = [&]() {
    for (;;) {
        const int y = nextRow.fetch_add(1, std::memory_order_relaxed);
        if (y >= cfg.height) break;
        computeRow(y, img, cfg);
    }
};

std::vector<std::thread> pool;
for (unsigned t = 0; t < numThreads; ++t) pool.emplace_back(worker);
for (auto& th : pool) th.join();
```

**Por que isso funciona bem:**

- **Sem condição de corrida:** cada linha é escrita por uma única thread, em posições distintas do vetor. Não há mutex.
- **`memory_order_relaxed` é suficiente:** o contador só precisa ser atômico (cada linha entregue uma única vez). A visibilidade da imagem para a thread principal é garantida pelo `join()`.
- **Balanceamento dinâmico:** linhas do centro da imagem custam muito mais que as das bordas. Com a fila atômica, quem termina cedo simplesmente pega mais linhas, em vez de ficar ocioso esperando uma divisão estática injusta.

### Fluxo do benchmark

```
warmup sequencial ─► checksum de referência
        │
        ├─► 5 execuções sequenciais  ─► média, desvio, mín, máx
        │
        └─► para N em {1, 2, 4, 8, ... hardware_concurrency}:
                5 execuções paralelas (cada uma validada por checksum)
                ─► tempo médio, speedup S = T_serial / T_paralelo, eficiência E = S / N
                        │
                        ▼
               tabela no terminal ─► (--csv) CSV ─► (--image) BMP do fractal
```

---

## Tecnologias

| Camada | Tecnologia | Uso no projeto |
| :--- | :--- | :--- |
| Linguagem | **C++17** | Implementação sequencial, concorrente, testes e exportação |
| Concorrência | `std::thread`, `std::atomic` | Pool de threads e fila de linhas lock-free |
| Medição | `std::chrono::steady_clock` | Relógio monotônico de alta precisão |
| Integridade | **FNV-1a 64 bits** | Checksum para provar equivalência serial × paralelo |
| Build | **CMake ≥ 3.16** + CTest | Build Release por padrão e execução dos testes |
| Compiladores | GCC, Clang, MSVC | `-Wall -Wextra -Wpedantic` (ou `/W4` no MSVC) |
| Imagem | BMP 24 bits manual + paleta LUT | Visualização do fractal sem bibliotecas externas |
| Análise | **Python**: Pandas, NumPy, Matplotlib, Seaborn | Estatísticas por processador, gráficos de barras e linha, matriz de correlação |

---

## Estrutura do repositório

```
mandelbrot-multithreading-ifpe/
├── CMakeLists.txt              # Build do benchmark e dos testes
├── src/
│   ├── mandelbrot.hpp          # Núcleo header-only: cálculo, threads, checksum, estatísticas, CLI
│   ├── image_export.hpp        # Exportador BMP 24 bits com paleta LUT
│   └── mandelbrot.cpp          # main(): orquestra warmup, benchmarks, CSV e imagem
├── tests/
│   └── mandelbrot_tests.cpp    # Testes unitários (CTest)
├── scripts/
│   ├── aed_threads.py          # Análise exploratória dos resultados (export do notebook Colab)
│   └── requirements.txt        # numpy, pandas, matplotlib, seaborn
├── results/
│   ├── benchmark_output.txt    # Saída bruta do terminal de uma execução
│   ├── bechmark-1.csv          # Dados consolidados CPU-4T e CPU-8T
│   └── mandelbrot.jpg          # Fractal renderizado
└── docs/                       # Artigo acadêmico (PDF/DOCX)
```

---

## Como compilar e executar

### Pré-requisitos

- Compilador com suporte a **C++17** (GCC ≥ 7, Clang ≥ 5 ou MSVC 2017+)
- **CMake ≥ 3.16** (recomendado)
- Python 3 com `pandas`, `numpy`, `matplotlib` e `seaborn` (opcional, só para a análise dos dados)

### Com CMake (recomendado)

```bash
git clone https://github.com/Thaynan-passos/mandelbrot-multithreading-ifpe.git
cd mandelbrot-multithreading-ifpe

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release

./build/mandelbrot                  # Linux / macOS
.\build\Release\mandelbrot.exe      # Windows (MSVC)
```

> **Importante:** meça sempre em modo **Release**. Em Debug, as otimizações desligadas distorcem completamente o benchmark.

### Sem CMake

```bash
# GCC / Clang
g++ -O2 -std=c++17 -pthread src/mandelbrot.cpp -o mandelbrot

# MSVC (Developer Command Prompt)
cl /O2 /std:c++17 /EHsc src/mandelbrot.cpp
```

### Dicas para medições confiáveis

- Use o notebook na tomada, em modo de alto desempenho.
- Feche navegadores e outros programas pesados.
- Repita a bateria algumas vezes: em notebooks, o *thermal throttling* faz o clock cair sob carga prolongada.

---

## Opções de linha de comando

| Flag | Descrição |
| :--- | :--- |
| `--hardware "<modelo>"` | Rótulo da máquina no CSV (padrão: `CPU-<N>T`). Essencial para comparar hardwares. |
| `--csv <caminho.csv>` | Exporta a tabela consolidada em CSV. |
| `--image <caminho.bmp>` | Exporta o fractal colorido em BMP 24 bits (gravado **depois** das medições). |
| `--help`, `-h` | Exibe a ajuda. |

**Exemplo completo:**

```bash
./build/mandelbrot \
  --hardware "Ryzen 3 7320U" \
  --csv results/ryzen.csv \
  --image results/mandelbrot.bmp
```

**Formato do CSV gerado:**

```csv
Hardware,Threads,Tempo_ms,DesvioPadrao_ms,Speedup,Eficiencia,Valido
CPU-8T,1,5739.49,10.88,1.00,1.00,sim
CPU-8T,2,2889.52,4.66,1.98,0.99,sim
```

**Trecho da saída no terminal** (exemplo real em `results/benchmark_output.txt`):

```
Tempo medio da versao sequencial: 3471.40 ms
Checksum de referencia (FNV-1a): 2942891627540283479

Threads   Tempo medio (ms)  Speedup (S)    Eficiencia (E)  Correto
1         3351.05           1.04           1.04            sim
2         1705.96           2.03           1.02            sim
4         911.28            3.81           0.95            sim
8         595.19            5.83           0.73            sim
```

---

## Testes automatizados

```bash
ctest --test-dir build --output-on-failure
```

Ou execute o binário diretamente: `./build/mandelbrot_tests`.

| Teste | O que valida |
| :--- | :--- |
| `testMandelbrotPoint` | Pontos conhecidos: origem, `(-2, 0)`, `(1, 1)`, fora do raio de escape, `maxIter = 0` |
| `testSerialVsParallelEquivalence` | Imagem e checksum paralelos idênticos aos sequenciais para 0, 1, 2, 4 e 8 threads |
| `testChecksumProperties` | FNV-1a determinístico e sensível a mudanças no byte baixo e no alto |
| `testStatsAndZeroDivisionGuard` | Média, desvio padrão, speedup e eficiência, incluindo proteção contra divisão por zero |
| `testBuildThreadCounts` | Sequência `1, 2, 4, 8...` sempre terminando no máximo da máquina |
| `testParseArgs` | CLI: `--csv`, `-h`, `--help`, argumentos ausentes e flags inválidas |
| `testViewportAspectRatio` | Proporção do viewport e correção de dimensões e escala inválidas |
| `testBmpExportFormatAndDeterminism` | Cabeçalho BMP, *padding* de linha, interior preto e BMP idêntico com 1 ou 4 threads |
| `testParseArgsImageAndHardware` | CLI: `--image` e `--hardware`, com e sem valores |

---

## Análise dos dados com Python

A análise dos resultados é feita pelo script [`scripts/aed_threads.py`](scripts/aed_threads.py), exportado de um notebook do Google Colab. Ele lê o CSV gerado pelo benchmark em C++ e produz a análise exploratória usada no artigo.

```bash
pip install -r scripts/requirements.txt

# Execute a partir da raiz do repositório (o script lê results/bechmark-1.csv)
python scripts/aed_threads.py
```

**O que o script faz:**

| Etapa | Descrição |
| :--- | :--- |
| Carga e descrição dos dados | Lê o CSV com Pandas, mostra dimensões e `describe()` das variáveis de entrada (`Hardware`, `Threads`) e das métricas (`Tempo_ms`, `DesvioPadrao_ms`, `Speedup`, `Eficiencia`) |
| Médias por processador | `groupby('Hardware')` com a média aritmética de cada métrica |
| Matriz de correlação | Heatmap de Pearson entre threads, tempo, desvio padrão, speedup e eficiência |
| Gráficos de barras | Média e desvio padrão de cada métrica por processador (Seaborn) |
| Curva tempo × threads | Gráfico de linha do tempo médio da CPU-8T, com o tempo sequencial como linha de referência |
| Visualização do fractal | Renderiza o conjunto de Mandelbrot com NumPy e Matplotlib (colormap `magma`) |

> **Observação:** o script exibe os gráficos com `plt.show()`, então precisa de um ambiente com interface gráfica (ou rode-o no Colab/Jupyter).

---

## Resultados

Testes em duas máquinas, ambas com **ArchLinux** e **G++**, 1920×1080, `MAX_ITER = 2000`, média de 5 execuções por configuração. Todas as execuções tiveram checksum idêntico à referência sequencial (`Valido = sim`).

| Rótulo | Processador | Núcleos / Threads lógicas |
| :--- | :--- | :---: |
| `CPU-4T` | Intel Core i3-5005U | 2 / 4 |
| `CPU-8T` | AMD Ryzen 3 7320U | 4 / 8 |

| Hardware | Threads | Tempo médio (ms) | Desvio (ms) | Speedup | Eficiência |
| :--- | :---: | ---: | ---: | :---: | :---: |
| CPU-4T | 1 | 10718,64 | 51,43 | 1,03 | 1,03 |
| CPU-4T | 2 | 5543,43 | 93,24 | 1,99 | 1,00 |
| CPU-4T | 4 | 3477,49 | 102,37 | **3,17** | 0,79 |
| CPU-8T | 1 | 5739,49 | 10,88 | 1,00 | 1,00 |
| CPU-8T | 2 | 2889,52 | 4,66 | 1,98 | 0,99 |
| CPU-8T | 4 | 1713,46 | 44,47 | 3,34 | 0,84 |
| CPU-8T | 8 | 1089,53 | 29,21 | **5,26** | 0,66 |

### O que os números mostram

- **O ganho é real e grande.** No Ryzen, o tempo cai de ~5,7 s para ~1,1 s (**5,26×**). No i3, de ~10,7 s para ~3,5 s (**3,17×**).
- **Até 2 threads o escalonamento é quase perfeito** (eficiência ≈ 99–100%) nas duas máquinas.
- **A eficiência cai à medida que as threads se aproximam do limite do hardware.** No Ryzen, de 1,00 com 1 thread para 0,66 com 8.
- **Threads lógicas não são núcleos.** Os 4 núcleos físicos do Ryzen e os 2 do i3 passam a dividir unidades de execução e cache com *Hyper-Threading/SMT* quando todas as threads estão ativas, e isso explica o ganho decrescente.
- **O desvio padrão não depende do número de threads.** A correlação com as demais métricas é baixa; a dispersão está associada à estabilidade térmica e ao escalonador do SO.
- **A correlação de Pearson confirma o padrão:** threads × speedup ≈ +0,99; threads × eficiência ≈ −0,97; threads × tempo ≈ −0,72.

---

## Metodologia de medição

| Cuidado | Como é tratado |
| :--- | :--- |
| Ruído de cache e clock | Rodada sequencial de **aquecimento** antes de qualquer medição |
| Precisão do relógio | `std::chrono::steady_clock` (monotônico) |
| Interferência de E/S | O tempo mede **apenas** o cálculo; CSV e BMP são gravados depois |
| Variação entre execuções | **5 repetições** por configuração, com média, desvio padrão, mínimo e máximo |
| Correção do paralelo | **Checksum FNV-1a** de cada execução comparado com a referência sequencial |
| Estado da imagem | O buffer é zerado antes de cada repetição |
| Otimização | Build **Release** forçado por padrão no CMake |

**Métricas:**

```
Speedup     S = T_serial / T_paralelo
Eficiência  E = S / N
```

---

## Por que o ganho não é linear?

- **Lei de Amdahl:** qualquer fração sequencial (criação e `join` das threads, preparação, verificação) limita o speedup máximo. Com fração paralelizável *f*, `S_max(N) = 1 / ((1 − f) + f/N)`.
- **Núcleos físicos × lógicos:** com SMT, duas threads no mesmo núcleo compartilham ALUs, barramentos e caches.
- **Desbalanceamento residual:** a fila dinâmica mitiga, mas não elimina, a espera das últimas linhas.
- **Frequência e temperatura:** com todos os núcleos sob carga, o boost cai (especialmente em notebooks).
- **Escalonador do SO:** processos em segundo plano disputam CPU.
- **Memória compartilhada:** contenção em cache e memória conforme mais threads escrevem na imagem.

---

## Contexto acadêmico e autores

Trabalho desenvolvido para a disciplina de **Sistemas Operacionais**.

| | |
| :--- | :--- |
| **Instituição** | Instituto Federal de Educação, Ciência e Tecnologia de Pernambuco (IFPE), Campus Paulista |
| **Curso** | Bacharelado em Análise e Desenvolvimento de Sistemas (ADS 2026.2) |
| **Docente** | Prof. Mércio Antônio O. de Andrade |
| **Autores** | Thaynan D'avila dos Passos · Gabriel Veríssimo · Matheus de Morais |

O artigo completo, com referencial teórico, metodologia, análise de resultados e referências, está em [`docs/`](docs/).

---

## Licença

Distribuído sob a **Apache License 2.0**. Consulte o arquivo [`LICENSE`](LICENSE) para mais detalhes.

---

## Referências

- AMDAHL, G. M. *Validity of the single processor approach to achieving large scale computing capabilities*. AFIPS '67, p. 483–485, 1967.
- GUSTAFSON, J. L. *Reevaluating Amdahl's law*. Communications of the ACM, v. 31, n. 5, p. 532–533, 1988.
- MANDELBROT, B. B. *Fractal aspects of the iteration of z → λz(1−z) for complex λ and z*. Annals of the New York Academy of Sciences, v. 357, p. 249–259, 1980.
- PEITGEN, H.-O.; JÜRGENS, H.; SAUPE, D. *Chaos and Fractals: New Frontiers of Science*. Springer-Verlag, 1992.
- SILBERSCHATZ, A.; GALVIN, P. B.; GAGNE, G. *Operating System Concepts*. 10. ed. Wiley, 2018.
- WILLIAMS, A. *C++ Concurrency in Action*. 2. ed. Manning, 2019.

---

<div align="center">

Feito no IFPE Campus Paulista.

</div>
