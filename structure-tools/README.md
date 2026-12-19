# Микроархитектурные измерения

Два опыта на C. Первый измеряет время операции при изменении рабочего набора, размещения страниц или порядка переходов. Второй измеряет первый и восьмой вызовы одного обработчика после фоновой работы.

| Инструмент | Что даёт |
| --- | --- |
| [Сниппеты](snippets/README.md) | Восемь пар нагрузок с одинаковым числом операций и проверкой результата |
| [Восстановление](recovery/recovery.c) | Задержка после паузы и стоимость чтения часов вокруг каждого вызова |
| [Сборщик PMU](linux/README.md) | События процессора за измеряемую пачку через Linux perf |
| [Счётчики и методика](methods.md) | Какие события сопоставлять для кешей, TLB и предсказателей и как интерпретировать разницу |

## Запуск

Нужны Python 3 и компилятор C11. Команды выполняются из корня репозитория.

```sh
python3 structure-tools/snippets/run.py --pairs pages direction --out results/ab
python3 structure-tools/snippets/run.py --pairs pages direction --out results/aa --aa
python3 structure-tools/recovery/run.py --gap-us 200 --out results/recovery
python3 structure-tools/summarize.py --ab results/ab --aa results/aa --recovery results/recovery
```

A/B сравнивает два варианта нагрузки, A/A повторяет один вариант для оценки шума. Каждый запуск записывает сырые измерения и параметры сборки в отдельный каталог. Сводка печатается в stdout.
