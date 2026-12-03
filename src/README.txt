PASTA: src/
FINALIDADE: Codigo-fonte em C++17 do projeto.

ARQUIVOS PRESENTES:
- mandelbrot.hpp:
  Modulo header-only com as constantes de configuracao (WIDTH = 1920,
  HEIGHT = 1080, MAX_ITER = 2000, viewport proporcional via center/scale/aspect),
  funcoes puras de calculo do conjunto de Mandelbrot (versao sequencial e
  concorrente via std::thread + std::atomic<int>), medicao de tempo
  (std::chrono::steady_clock), checksum FNV-1a de 64 bits, estatisticas
  (media e desvio padrao) e parser de CLI (--hardware, --csv, --image).

- image_export.hpp:
  Exportador deterministico de imagem BMP 24 bits sem dependencias externas,
  utilizando paleta 1D (LUT de 256 cores) e interior preto para validacao
  visual e comparacao bit-a-bit entre configuracoes de hardware.

- mandelbrot.cpp:
  Ponto de entrada do programa. Orquestra o aquecimento (warmup), as baterias
  de testes sequencial e concorrente (1, 2, 4, 8... ate hardware_concurrency),
  imprime a tabela comparativa no terminal, permite exportacao para CSV
  automatica em results/tabela_resultados.csv (ou caminho customizado com --csv)
  e geracao opcional da imagem BMP (--image).

TESTES AUTOMATIZADOS:
- ../tests/mandelbrot_tests.cpp:
  Suite de testes unitarios integrada ao CTest validando calculo de pontos,
  equivalencia serial vs. paralelo, viewport proporcional, exportacao e
  determinismo BMP, checksum FNV-1a, estatisticas, parser de CLI e
  validacao das opcoes de exportacao.
