PASTA: src/
FINALIDADE: Codigo-fonte em C++17 do projeto.

ARQUIVOS PRESENTES:
- mandelbrot.hpp:
  Modulo header-only com as constantes de configuracao (WIDTH = 1920,
  HEIGHT = 1080, MAX_ITER = 2000, limites Re e Im), funcoes puras de calculo
  do conjunto de Mandelbrot (versao sequencial e concorrente via std::thread
  + std::atomic<int>), medicao de tempo (std::chrono::steady_clock), checksum
  FNV-1a de 64 bits, estatisticas (media e desvio padrao) e parser de CLI.

- mandelbrot.cpp:
  Ponto de entrada do programa. Orquestra o aquecimento (warmup), as baterias
  de testes sequencial e concorrente (1, 2, 4, 8... ate hardware_concurrency),
  imprime a tabela comparativa no terminal, persiste os dados em SQLite e
  permite exportacao opcional para CSV (--csv).

- database.hpp:
  Camada de persistencia atomica em SQLite3 com RAII, prepared statements e
  suporte a caminhos UTF-8, gravando sessoes, resultados consolidados e
  execucoes individuais.

TESTES AUTOMATIZADOS:
- ../tests/mandelbrot_tests.cpp:
  Suite de testes unitarios integrada ao CTest validando calculo de pontos,
  equivalencia serial vs. paralelo, checksum FNV-1a, estatisticas, parser de
  CLI e persistencia/integridade referencial no SQLite.
