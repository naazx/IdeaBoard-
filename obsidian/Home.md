# IdeaBoard — командне сховище

Лабораторна робота №7, варіант 4 — **IdeaBoard** (дошка ідей і голосування).

Контракт протоколу, архітектура й правила для агентів — у `README.md` у корені репозиторію. Тут лише командні нотатки.

## Навігація

- [[Ролі]] — хто за що відповідає
- [[Прогрес]] — етапи M0–M4 і журнал виконаної роботи
- [[Рішення]] — журнал рішень і змін контракту
- [[Захист/Підготовка|Підготовка до захисту]]

## Коротко про проєкт

- **Процеси:** `server` (BoardServer), 3 × `client` (A, B, C), `tally` (TallyService), `bench` для T7
- **IPC:** TCP `127.0.0.1:50707` (клієнти ↔ сервер) + два анонімні pipe (сервер ↔ tally)
- **Стек:** Linux у Docker `ubuntu:24.04`, C++17, CMake
- **Фази:** IDLE → IDEAS → VOTING → CLOSED (автоматично за таймером)

## Корисні команди

```bash
docker start ideaboard
docker exec -it ideaboard bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
./build/server --port 50707
./build/client --port 50707 --id A
```
