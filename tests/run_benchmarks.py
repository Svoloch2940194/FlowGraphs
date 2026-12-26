#!/usr/bin/env python3
"""Запуск бенчмарков OpenMP и MPI и проверка ускорения."""

import argparse
import os
import re
import shutil
import subprocess
import sys

def run(cmd, env=None):
    print("$", " ".join(cmd), flush=True)
    proc = subprocess.run(cmd, env=env, text=True, capture_output=True)
    if proc.stdout:
        print(proc.stdout, end="")
    if proc.stderr:
        print(proc.stderr, end="", file=sys.stderr)
    if proc.returncode != 0:
        raise SystemExit(f"Команда завершилась с кодом {proc.returncode}: {' '.join(cmd)}")
    return proc.stdout

def parse_omp(out):
    rows = []
    for m in re.finditer(r"OMP threads=(\d+) time_ms=([0-9.]+) speedup=([0-9.]+)", out):
        rows.append((int(m.group(1)), float(m.group(2)), float(m.group(3))))
    return rows

def parse_mpi(out):
    rows = []
    for m in re.finditer(r"MPI np=(\d+) time_ms=([0-9.]+)", out):
        rows.append((int(m.group(1)), float(m.group(2))))
    return rows

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", default=None)
    parser.add_argument("--blocks", type=int, default=500)
    parser.add_argument("--left", type=int, default=64)
    parser.add_argument("--right", type=int, default=16)
    parser.add_argument("--sink-cap", default="1")
    parser.add_argument("--reps", type=int, default=5)
    parser.add_argument("--mpi-ranks", default="1,2,4")
    parser.add_argument("--min-speedup", type=float, default=1.5)
    parser.add_argument("--threads", default=None,
                        help="значение OMP_NUM_THREADS для bench-mpi (необязательно)")
    args = parser.parse_args()

    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    build = args.build_dir or os.path.join(root, "build")
    env = os.environ.copy()
    env.setdefault("OMP_PROC_BIND", "close")
    env.setdefault("OMP_PLACES", "cores")
    if args.threads is not None:
        env["OMP_NUM_THREADS"] = args.threads

    graph_args = [str(args.blocks), str(args.left), str(args.right),
                  str(args.sink_cap), str(args.reps)]

    omp_out = run([os.path.join(build, "bench-omp"), *graph_args], env=env)
    omp_rows = parse_omp(omp_out)
    if not omp_rows:
        raise SystemExit("Не удалось разобрать вывод bench-omp")
    omp_speedups = {t: s for t, _, s in omp_rows}
    omp_best_threads = max(omp_speedups, key=omp_speedups.get)
    omp_best = omp_speedups[omp_best_threads]

    mpirun = shutil.which("mpirun") or shutil.which("mpiexec")
    if not mpirun:
        raise SystemExit("mpirun/mpiexec не найден")
    mpi_rows = []
    base_flags = [mpirun]
    if os.geteuid() == 0:
        base_flags.append("--allow-run-as-root")
    base_flags.append("--oversubscribe")
    for np in [int(x) for x in args.mpi_ranks.split(",") if x.strip()]:
        out = run([*base_flags, "-np", str(np),
                   os.path.join(build, "bench-mpi"), *graph_args], env=env)
        rows = parse_mpi(out)
        if not rows:
            raise SystemExit(f"Не удалось разобрать вывод bench-mpi для np={np}")
        mpi_rows.append((np, rows[0][1]))

    if not mpi_rows or mpi_rows[0][0] != 1:
        raise SystemExit("Для расчёта MPI speedup нужен запуск с np=1")
    mpi_base = mpi_rows[0][1]
    mpi_speedups = {np: mpi_base / t for np, t in mpi_rows}
    mpi_best_np = max(mpi_speedups, key=mpi_speedups.get)
    mpi_best = mpi_speedups[mpi_best_np]

    print("\n=== Итоговая сводка ===")
    print(f"OpenMP: лучшее ускорение {omp_best:.2f}x на {omp_best_threads} потоках")
    print(f"MPI:    лучшее ускорение {mpi_best:.2f}x на {mpi_best_np} рангах")
    print(f"Требуемое минимальное ускорение: {args.min_speedup:.2f}x")

    failed = False
    if omp_best < args.min_speedup:
        print(f"FAIL: OpenMP ускорение {omp_best:.2f}x < {args.min_speedup:.2f}x")
        failed = True
    if mpi_best < args.min_speedup:
        print(f"FAIL: MPI ускорение {mpi_best:.2f}x < {args.min_speedup:.2f}x")
        failed = True
    if failed:
        return 1
    print("OK: ускорение подтверждено")
    return 0

if __name__ == "__main__":
    sys.exit(main())
