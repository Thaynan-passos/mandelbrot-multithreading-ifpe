#!/usr/bin/env python3
"""
Gera grafico comparativo de Speedup (Real vs Ideal) e Eficiencia a partir dos
resultados salvos no banco SQLite ou no arquivo CSV do benchmark de Mandelbrot.
"""

import argparse
import csv
import sqlite3
import sys
from pathlib import Path
from typing import Dict, List, Optional, Tuple


def load_from_sqlite(
    db_path: Path, session_id: Optional[int]
) -> Tuple[int, List[Dict[str, float]]]:
    """Carrega os resultados consolidados de uma sessao do banco SQLite."""
    if not db_path.is_file():
        raise FileNotFoundError(
            f"Banco de dados SQLite nao encontrado em '{db_path}'."
        )

    with sqlite3.connect(str(db_path)) as conn:
        conn.row_factory = sqlite3.Row
        cursor = conn.cursor()

        if session_id is None:
            cursor.execute(
                "SELECT id FROM benchmark_sessions ORDER BY id DESC LIMIT 1;"
            )
            row = cursor.fetchone()
            if row is None:
                raise ValueError(
                    "Nenhuma sessao de benchmark encontrada no banco SQLite."
                )
            target_session_id = int(row["id"])
        else:
            target_session_id = session_id

        cursor.execute(
            """
            SELECT threads, avg_time_ms, std_dev_ms, speedup, efficiency, is_valid
            FROM benchmark_results
            WHERE session_id = ?
            ORDER BY threads ASC;
            """,
            (target_session_id,),
        )
        rows = cursor.fetchall()
        if not rows:
            raise ValueError(
                f"Nenhum resultado encontrado para a sessao #{target_session_id}."
            )

        data: List[Dict[str, float]] = []
        for r in rows:
            data.append(
                {
                    "threads": float(r["threads"]),
                    "avg_time_ms": float(r["avg_time_ms"]),
                    "std_dev_ms": float(r["std_dev_ms"]),
                    "speedup": float(r["speedup"]),
                    "efficiency": float(r["efficiency"]),
                    "is_valid": float(r["is_valid"]),
                }
            )
        return target_session_id, data


def export_csv(csv_path: Path, rows: List[Dict[str, float]]) -> None:
    """Exporta os dados consolidados para CSV para referencia e auditoria."""
    csv_path.parent.mkdir(parents=True, exist_ok=True)
    with csv_path.open("w", newline="", encoding="utf-8") as fp:
        writer = csv.writer(fp)
        writer.writerow(
            [
                "Threads",
                "Tempo_ms",
                "DesvioPadrao_ms",
                "Speedup",
                "Eficiencia",
                "Valido",
            ]
        )
        for row in rows:
            writer.writerow(
                [
                    int(row["threads"]),
                    f"{row['avg_time_ms']:.2f}",
                    f"{row['std_dev_ms']:.2f}",
                    f"{row['speedup']:.2f}",
                    f"{row['efficiency']:.2f}",
                    "sim" if row["is_valid"] >= 1.0 else "nao",
                ]
            )


def load_from_csv(csv_path: Path) -> List[Dict[str, float]]:
    """Carrega os resultados consolidados diretamente de um arquivo CSV."""
    if not csv_path.is_file():
        raise FileNotFoundError(
            f"Arquivo CSV nao encontrado em '{csv_path}'."
        )

    data: List[Dict[str, float]] = []
    with csv_path.open("r", newline="", encoding="utf-8") as fp:
        reader = csv.DictReader(fp)
        for r in reader:
            valido_str = (r.get("Valido") or "").strip().lower()
            data.append(
                {
                    "threads": float(r["Threads"]),
                    "avg_time_ms": float(r["Tempo_ms"]),
                    "std_dev_ms": float(r.get("DesvioPadrao_ms", 0.0)),
                    "speedup": float(r["Speedup"]),
                    "efficiency": float(r["Eficiencia"]),
                    "is_valid": 1.0 if valido_str in ("sim", "1", "true") else 0.0,
                }
            )

    if not data:
        raise ValueError(f"O arquivo CSV '{csv_path}' esta vazio.")

    data.sort(key=lambda item: item["threads"])
    return data


def plot_results(
    rows: List[Dict[str, float]], output_path: Path, subtitle: str
) -> None:
    """Gera o grafico com paineis de Speedup (Real vs Ideal) e Eficiencia."""
    try:
        import matplotlib.pyplot as plt
    except ImportError as exc:
        raise RuntimeError(
            "Biblioteca 'matplotlib' nao encontrada. Instale com: pip install matplotlib"
        ) from exc

    threads = [int(r["threads"]) for r in rows]
    speedups = [r["speedup"] for r in rows]
    efficiencies = [r["efficiency"] * 100.0 for r in rows]

    fig, (ax_speedup, ax_eff) = plt.subplots(1, 2, figsize=(12, 5))
    fig.suptitle(
        f"Desempenho Multithreading - Conjunto de Mandelbrot ({subtitle})",
        fontsize=13,
        fontweight="bold",
    )

    # Painel 1: Speedup Real vs Ideal (S = N)
    ax_speedup.plot(
        threads,
        threads,
        linestyle="--",
        color="#6c757d",
        label="Speedup Ideal (S = N)",
    )
    ax_speedup.plot(
        threads,
        speedups,
        marker="o",
        linewidth=2,
        color="#0d6efd",
        label="Speedup Real",
    )
    for t, s in zip(threads, speedups):
        ax_speedup.annotate(
            f"{s:.2f}x",
            (t, s),
            textcoords="offset points",
            xytext=(0, 8),
            ha="center",
            fontsize=8,
        )
    ax_speedup.set_title("Curva de Speedup")
    ax_speedup.set_xlabel("Numero de Threads (N)")
    ax_speedup.set_ylabel("Speedup (S = T_serial / T_paralelo)")
    ax_speedup.set_xticks(threads)
    ax_speedup.grid(True, linestyle=":", alpha=0.6)
    ax_speedup.legend()

    # Painel 2: Eficiencia (%)
    ax_eff.plot(
        threads,
        efficiencies,
        marker="s",
        linewidth=2,
        color="#198754",
        label="Eficiencia (%)",
    )
    ax_eff.axhline(
        100.0,
        linestyle="--",
        color="#6c757d",
        linewidth=1,
        label="Eficiencia Ideal (100%)",
    )
    for t, eff in zip(threads, efficiencies):
        ax_eff.annotate(
            f"{eff:.1f}%",
            (t, eff),
            textcoords="offset points",
            xytext=(0, 8),
            ha="center",
            fontsize=8,
        )
    ax_eff.set_title("Eficiencia Paralela")
    ax_eff.set_xlabel("Numero de Threads (N)")
    ax_eff.set_ylabel("Eficiencia (%)")
    ax_eff.set_xticks(threads)
    ax_eff.set_ylim(0, max(115.0, max(efficiencies) + 10.0))
    ax_eff.grid(True, linestyle=":", alpha=0.6)
    ax_eff.legend()

    output_path.parent.mkdir(parents=True, exist_ok=True)
    fig.tight_layout(rect=[0, 0, 1, 0.94])
    fig.savefig(output_path, dpi=150)
    plt.close(fig)


def parse_cli_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Gera grafico de Speedup e Eficiencia do benchmark Mandelbrot."
    )
    parser.add_argument(
        "--db",
        type=Path,
        default=Path("results/mandelbrot_results.db"),
        help="Caminho do banco SQLite (padrao: results/mandelbrot_results.db)",
    )
    parser.add_argument(
        "--csv",
        type=Path,
        default=Path("results/tabela_resultados.csv"),
        help="Caminho do CSV de entrada/saida (padrao: results/tabela_resultados.csv)",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=Path("results/grafico_speedup.png"),
        help="Caminho da imagem PNG gerada (padrao: results/grafico_speedup.png)",
    )
    parser.add_argument(
        "--session-id",
        type=int,
        default=None,
        help="ID especifico da sessao no SQLite (padrao: sessao mais recente)",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_cli_args()

    try:
        if args.db.is_file():
            session_id, rows = load_from_sqlite(args.db, args.session_id)
            export_csv(args.csv, rows)
            subtitle = f"Sessao #{session_id}"
            print(f"CSV atualizado a partir do SQLite: {args.csv}")
        else:
            rows = load_from_csv(args.csv)
            subtitle = "Dados CSV"

        plot_results(rows, args.output, subtitle)
        print(f"Grafico gerado com sucesso em: {args.output}")
        return 0
    except Exception as exc:
        print(f"Erro ao gerar grafico: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
