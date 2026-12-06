# Запуск перевірок IdeaBoard

У контейнері `ideaboard` з кореня репозиторію зібрати спільну версію компонентів:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

| Команда | Результат |
|---|---|
| `bash tests/t1.sh` | Підтверджує п'ять одночасних процесів, три відповіді `PROBE` і збіг токенів у журналі сервера й `tally`. |
| `bash tests/t2.sh` | Виконує контрольний раунд A/B/C і звіряє відповіді, події та `ranking.csv`. |
| `bash tests/t5.sh` | Завершує тестовий клієнт B без `QUIT`, перевіряє роботу A/C і повторний вхід B. |
| `bash tests/t7.sh` | Запускає три серії з 1, 5 і 10 підключеннями, по 50 `PROBE` на кожному. Кожна серія стартує зі свіжим сервером. |

Кожна команда приймає необов'язковий порт і папку збірки, наприклад `bash tests/t1.sh 50708 build`. Вивід, журнали та інші докази залишаються в окремих папках під `results/`. T7 також друкує шлях до спільного `bench.csv` і записує папки трьох запусків у `runs.txt`.

Самоперевірка метрик T7 працює без сервера:

```bash
g++ -std=c++17 -Wall -Wextra -pedantic -I. bench/metrics.cpp bench/metrics_selftest.cpp -o build/metrics_selftest
./build/metrics_selftest
```
