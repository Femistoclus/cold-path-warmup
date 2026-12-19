# Парные микробенчмарки

Каждая пара выполняет одинаковое число операций в двух вариантах нагрузки. Скрипт чередует порядок запусков и проверяет контрольные суммы.

| Пара | Что меняется |
| --- | --- |
| `data-small`, `data-medium`, `data-large` | Три последовательных сравнения рабочих наборов (16 КиБ → 1 МиБ → 16 МиБ → 64 МиБ) при зависимом чтении. [Код](data.c) |
| `pages` | Одни и те же 2048 узлов размещены плотно или по одному на страницу. [Код](data.c) |
| `instruction-pages` | Раскладка 128 функций при одинаковом порядке вызовов. [Код](instruction_pages.c) |
| `direction`, `indirect` | Порядок выбора двух целей для условного перехода или вызова через указатель. [Код](branches.c) |
| `frontend` | Степень развёртки одного арифметического цикла. [Код](frontend.c) |

Запуск из корня репозитория. Для A/A добавить `--aa` и выбрать новый каталог.

```bash
python3 structure-tools/snippets/run.py --pairs pages direction --repeats 8 --out results/structure-ab
```

Для Broadwell-EP команда `COLDPATH_CACHE_PROFILE=bdx python3 structure-tools/snippets/run.py --pairs data-small data-medium data-large --out results/bdx-cache` задаёт пары 16/128 КиБ, 128 КиБ/1 МиБ и 16/64 МиБ.

В `samples.csv` одна строка на процесс. Среднее время операции равно `elapsed_ns / operations`. Флаги компилятора и SHA бинарника записаны в `metadata.json`. [Счётчики для каждой пары](../methods.md)
