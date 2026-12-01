#!/usr/bin/env python3
"""
Gera grafico comparativo com 3 paineis (Tempo Medio +- Desvio Padrao, Speedup
Real vs Ideal e Eficiencia %) para uma ou multiplas configuracoes de hardware,
a partir de bancos SQLite e/ou arquivos CSV do benchmark de Mandelbrot.
"""

import argparse
import csv
import sqlite3
import sys
from pathlib import Path
from typing import Dict, List, Optional, Tuple


SeriesMap = Dict[str, List[Dict[str, float]]]


def get_table_columns(conn: sqlite3.Connection, table_name: str) -> List[str]:
    """Retorna os nomes das colunas existentes em uma tabela SQLite."""
    cursor = conn.execute(f"PRAGMA table_info({table_name});")
    return [str(row[1]) for row in cursor.fetchall()]


def load_sessions_from_sqlite(
    db_path: Path,
    session_ids: Optional[List[int]],
    compare_hardware: bool,
) -> SeriesMap:
    """
    Carrega series de resultados do SQLite agrupadas por configuracao de hardware.
    Se houver multiplos hardware_label e nenhum session_id especifico for passado,
    seleciona automaticamente a sessao mais recente de cada hardware.
    """
    if not db_path.is_file():
        raise FileNotFoundError(
            f"Banco de dados SQLite nao encontrado em '{db_path}'."
        )

    series: SeriesMap = {}
    with sqlite3.connect(str(db_path)) as conn:
        conn.row_factory = sqlite3.Row
        session_cols = get_table_columns(conn, "benchmark_sessions")
        result_cols = get_table_columns(conn, "benchmark_results")

        has_hw_label = "hardware_label" in session_cols
        has_std_dev = "std_dev_ms" in result_cols
        hw_select = "hardware_label" if has_hw_label else "'Nao informado' AS hardware_label"
        std_select = "std_dev_ms" if has_std_dev else "0.0 AS std_dev_ms"

        cursor = conn.cursor()
        if session_ids:
            placeholders = ",".join("?" for _ in session_ids)
            cursor.execute(
                f"""
                SELECT id, {hw_select}, hardware_threads
                FROM benchmark_sessions
                WHERE id IN ({placeholders})
                ORDER BY id ASC;
                """,
                session_ids,
            )
            selected_sessions = cursor.fetchall()
        else:
            cursor.execute(
                f"""
                SELECT id, {hw_select}, hardware_threads
                FROM benchmark_sessions
                ORDER BY id DESC;
                """
            )
            all_sessions = cursor.fetchall()
            if not all_sessions:
                raise ValueError(
                    f"Nenhuma sessao de benchmark encontrada em '{db_path}'."
                )

            distinct_labels = {str(row["hardware_label"]) for row in all_sessions}
            if compare_hardware or len(distinct_labels) > 1:
                seen = set()
                selected_sessions = []
                for row in all_sessions:
                    label = str(row["hardware_label"])
                    if label not in seen:
                        seen.add(label)
                        selected_sessions.append(row)
                selected_sessions.reverse()
            else:
                selected_sessions = [all_sessions[0]]

        if not selected_sessions:
            raise ValueError(
                f"Nenhuma sessao correspondente encontrada em '{db_path}'."
            )

        for sess in selected_sessions:
            sid = int(sess["id"])
            raw_label = str(sess["hardware_label"]).strip()
            hw_threads = int(sess["hardware_threads"])
            label = raw_label if raw_label else f"Sessao #{sid} ({hw_threads}T)"
            if label in series:
                label = f"{label} (#{sid})"

            cursor.execute(
                f"""
                SELECT threads, avg_time_ms, {std_select}, speedup, efficiency, is_valid
                FROM benchmark_results
                WHERE session_id = ?
                ORDER BY threads ASC;
                """,
                (sid,),
            )
            rows = cursor.fetchall()
            if not rows:
                continue

            series[label] = [
                {
                    "threads": float(r["threads"]),
                    "avg_time_ms": float(r["avg_time_ms"]),
                    "std_dev_ms": float(r["std_dev_ms"]),
                    "speedup": float(r["speedup"]),
                    "efficiency": float(r["efficiency"]),
                    "is_valid": float(r["is_valid"]),
                }
                for r in rows
            ]

    if not series:
        raise ValueError(f"Nenhum resultado encontrado para plotagem em '{db_path}'.")
    return series


def load_from_csv_files(csv_paths: List[Path]) -> SeriesMap:
    """Carrega series de resultados de um ou mais arquivos CSV (legado ou multi-hardware)."""
    series: SeriesMap = {}

    for csv_path in csv_paths:
        if not csv_path.is_file():
            raise FileNotFoundError(
                f"Arquivo CSV nao encontrado em '{csv_path}'."
            )

        with csv_path.open("r", newline="", encoding="utf-8") as fp:
            reader = csv.DictReader(fp)
            rows_read = 0
            for r in reader:
                rows_read += 1
                hw_label = (r.get("Hardware") or "").strip() or csv_path.stem
                valido_str = (r.get("Valido") or "").strip().lower()
                item = {
                    "threads": float(r["Threads"]),
                    "avg_time_ms": float(r["Tempo_ms"]),
                    "std_dev_ms": float(r.get("DesvioPadrao_ms", 0.0)),
                    "speedup": float(r["Speedup"]),
                    "efficiency": float(r["Eficiencia"]),
                    "is_valid": 1.0 if valido_str in ("sim", "1", "true") else 0.0,
                }
                series.setdefault(hw_label, []).append(item)

            if rows_read == 0:
                raise ValueError(f"O arquivo CSV '{csv_path}' esta vazio.")

    for rows in series.values():
        rows.sort(key=lambda item: item["threads"])
    return series


def export_consolidated_csv(csv_path: Path, series: SeriesMap) -> None:
    """Exporta todas as series carregadas para um CSV consolidado multi-hardware."""
    csv_path.parent.mkdir(parents=True, exist_ok=True)
    with csv_path.open("w", newline="", encoding="utf-8") as fp:
        writer = csv.writer(fp)
        writer.writerow(
            [
                "Hardware",
                "Threads",
                "Tempo_ms",
                "DesvioPadrao_ms",
                "Speedup",
                "Eficiencia",
                "Valido",
            ]
        )
        for hw_label, rows in series.items():
            for row in rows:
                writer.writerow(
                    [
                        hw_label,
                        int(row["threads"]),
                        f"{row['avg_time_ms']:.2f}",
                        f"{row['std_dev_ms']:.2f}",
                        f"{row['speedup']:.2f}",
                        f"{row['efficiency']:.2f}",
                        "sim" if row["is_valid"] >= 1.0 else "nao",
                    ]
                )


def plot_multi_hardware(series: SeriesMap, output_path: Path) -> None:
    """Gera imagem comparativa com 3 paineis: Tempo, Speedup e Eficiencia."""
    try:
        import matplotlib.pyplot as plt
    except ImportError as exc:
        raise RuntimeError(
            "Biblioteca 'matplotlib' nao encontrada. Instale com: pip install matplotlib"
        ) from exc

    all_threads = sorted(
        {int(item["threads"]) for rows in series.values() for item in rows}
    )
    if not all_threads:
        raise ValueError("Nao ha pontos suficientes para gerar o grafico.")

    colors = ["#0d6efd", "#dc3545", "#198754", "#fd7e14", "#6f42c1", "#20c997"]
    markers = ["o", "s", "^", "D", "v", "P"]

    fig, (ax_time, ax_speedup, ax_eff) = plt.subplots(1, 3, figsize=(17, 5.4))
    title_suffix = (
        f"Comparativo entre {len(series)} configuracoes de hardware"
        if len(series) > 1
        else next(iter(series.keys()))
    )
    fig.suptitle(
        f"Desempenho Multithreading - Conjunto de Mandelbrot ({title_suffix})",
        fontsize=13,
        fontweight="bold",
    )

    # Linha de referencia ideal para Speedup e Eficiencia
    ax_speedup.plot(
        all_threads,
        all_threads,
        linestyle="--",
        color="#6c757d",
        linewidth=1.3,
        label="Speedup Ideal (S = N)",
    )
    ax_eff.axhline(
        100.0,
        linestyle="--",
        color="#6c757d",
        linewidth=1.3,
        label="Eficiencia Ideal (100%)",
    )

    max_eff = 100.0
    for idx, (hw_label, rows) in enumerate(series.items()):
        color = colors[idx % len(colors)]
        marker = markers[idx % len(markers)]

        threads = [int(r["threads"]) for r in rows]
        times = [r["avg_time_ms"] for r in rows]
        std_devs = [r["std_dev_ms"] for r in rows]
        speedups = [r["speedup"] for r in rows]
        efficiencies = [r["efficiency"] * 100.0 for r in rows]
        if efficiencies:
            max_eff = max(max_eff, max(efficiencies))

        # Painel 1: Tempo medio +- desvio padrao
        ax_time.errorbar(
            threads,
            times,
            yerr=std_devs,
            marker=marker,
            linewidth=2,
            capsize=4,
            color=color,
            label=hw_label,
        )

        # Painel 2: Speedup Real
        ax_speedup.plot(
            threads,
            speedups,
            marker=marker,
            linewidth=2,
            color=color,
            label=hw_label,
        )

        # Painel 3: Eficiencia (%)
        ax_eff.plot(
            threads,
            efficiencies,
            marker=marker,
            linewidth=2,
            color=color,
            label=hw_label,
        )

        if len(series) == 1:
            for t, tm, sp, ef in zip(threads, times, speedups, efficiencies):
                ax_time.annotate(
                    f"{tm:.0f} ms",
                    (t, tm),
                    textcoords="offset points",
                    xytext=(0, 8),
                    ha="center",
                    fontsize=8,
                )
                ax_speedup.annotate(
                    f"{sp:.2f}x",
                    (t, sp),
                    textcoords="offset points",
                    xytext=(0, 8),
                    ha="center",
                    fontsize=8,
                )
                ax_eff.annotate(
                    f"{ef:.1f}%",
                    (t, ef),
                    textcoords="offset points",
                    xytext=(0, 8),
                    ha="center",
                    fontsize=8,
                )

    ax_time.set_title("Tempo Medio de Execucao (± Desvio)")
    ax_time.set_xlabel("Numero de Threads (N)")
    ax_time.set_ylabel("Tempo medio (ms)")
    ax_time.set_xticks(all_threads)
    ax_time.grid(True, linestyle=":", alpha=0.6)
    ax_time.legend()

    ax_speedup.set_title("Curva de Speedup (Real vs. Ideal)")
    ax_speedup.set_xlabel("Numero de Threads (N)")
    ax_speedup.set_ylabel("Speedup (S = T_serial / T_paralelo)")
    ax_speedup.set_xticks(all_threads)
    ax_speedup.grid(True, linestyle=":", alpha=0.6)
    ax_speedup.legend()

    ax_eff.set_title("Eficiencia Paralela")
    ax_eff.set_xlabel("Numero de Threads (N)")
    ax_eff.set_ylabel("Eficiencia (%)")
    ax_eff.set_xticks(all_threads)
    ax_eff.set_ylim(0, max(115.0, max_eff + 10.0))
    ax_eff.grid(True, linestyle=":", alpha=0.6)
    ax_eff.legend()

    output_path.parent.mkdir(parents=True, exist_ok=True)
    fig.tight_layout(rect=[0, 0, 1, 0.93])
    fig.savefig(output_path, dpi=150)
    plt.close(fig)


def merge_series(target: SeriesMap, incoming: SeriesMap) -> None:
    """Mescla dicionarios de series preservando nomes distintos em caso de colisao."""
    for label, rows in incoming.items():
        unique_label = label
        suffix = 2
        while unique_label in target:
            unique_label = f"{label} ({suffix})"
            suffix += 1
        target[unique_label] = rows


def parse_cli_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=(
            "Gera grafico comparativo (Tempo, Speedup e Eficiencia) para uma ou "
            "multiplas configuracoes de hardware."
        )
    )
    parser.add_argument(
        "--db",
        type=Path,
        nargs="+",
        default=None,
        help="Um ou mais bancos SQLite de entrada (padrao: results/mandelbrot_results.db)",
    )
    parser.add_argument(
        "--csv",
        type=Path,
        nargs="+",
        default=None,
        help="Um ou mais arquivos CSV para comparacao direta",
    )
    parser.add_argument(
        "--session-ids",
        type=int,
        nargs="+",
        default=None,
        help="IDs especificos de sessoes a comparar dentro do SQLite",
    )
    parser.add_argument(
        "--compare-hardware",
        action="store_true",
        help="Seleciona a sessao mais recente de cada hardware_label encontrado",
    )
    parser.add_argument(
        "--export-csv",
        type=Path,
        default=Path("results/tabela_resultados.csv"),
        help="Caminho para consolidar o CSV ao ler do SQLite (padrao: results/tabela_resultados.csv)",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=Path("results/grafico_speedup.png"),
        help="Caminho da imagem PNG gerada (padrao: results/grafico_speedup.png)",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_cli_args()

    try:
        merged_series: SeriesMap = {}
        loaded_from_sqlite = False

        if args.csv:
            merge_series(merged_series, load_from_csv_files(args.csv))

        db_paths = args.db
        if db_paths is None and not args.csv:
            default_db = Path("results/mandelbrot_results.db")
            if default_db.is_file():
                db_paths = [default_db]
            else:
                default_csv = Path("results/tabela_resultados.csv")
                merge_series(merged_series, load_from_csv_files([default_csv]))

        if db_paths:
            loaded_from_sqlite = True
            for db_path in db_paths:
                db_series = load_sessions_from_sqlite(
                    db_path,
                    args.session_ids,
                    args.compare_hardware,
                )
                merge_series(merged_series, db_series)

        if loaded_from_sqlite:
            export_consolidated_csv(args.export_csv, merged_series)
            print(f"CSV consolidado salvo em: {args.export_csv}")

        plot_multi_hardware(merged_series, args.output)
        print(f"Grafico comparativo gerado com sucesso em: {args.output}")
        return 0
    except Exception as exc:
        print(f"Erro ao gerar grafico: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
