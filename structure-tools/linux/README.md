# Сбор счётчиков через perf

`pmu-stat.sh` считает события пользовательского кода одного потока. С флагом `--region` счётчики включаются после разминки `structure-demo` и выключаются после измеряемого цикла. Для этого нужны опции perf `--control` и `--delay=-1`. Без флага окно охватывает весь запуск команды.

Пример из корня репозитория. Укажите доступный номер CPU. Для каждой записи нужен новый каталог.

```bash
CPU=2
OUT=results/structure-pmu
python3 structure-tools/snippets/run.py --out "$OUT" --build-only
for variant in compact wide; do
  ./structure-tools/linux/pmu-stat.sh --region --output "$OUT/$variant" -- \
    taskset -c "$CPU" "$OUT/structure-demo" pages "$variant"
done
```

По умолчанию группа включает `cycles`, `instructions`, `branches` и `branch-misses`. Для опыта `pages` на Skylake client можно передать `--group '{dtlb_load_misses.stlb_hit,dtlb_load_misses.walk_completed}'`. Имена для конкретного CPU показывает `perf list --details`. [Справочник счётчиков и методов](../methods.md)

`perf.stat` содержит исходные значения, `manifest.txt` — команду и сведения о машине, `quality.txt` — результат проверки. Для каждого события нужны положительное время счёта и 100% покрытия по отчёту perf. Обмен с perf на границах окна влияет на короткие измерения. Время нагрузки измеряйте отдельным прогоном.
