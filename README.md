# IdeaBoard — дошка ідей та голосування

Лабораторна робота №7 «Організація взаємодії між процесами. Проєкт», дисципліна «Операційні системи».
**Варіант 4 — IdeaBoard.**

Команда: **Назар** (сервер), **Ілля** (клієнт і протокол), **Арсен** (TallyService і внутрішній IPC), **Ростик** (тести, журнал, продуктивність).

> Цей файл є **єдиним джерелом правди** для людей і AI-агентів. Якщо код суперечить README, то правий README,
> а код треба виправити. Змінювати контракт можна лише окремим комітом у README після згоди команди (див. §10).

---

## Зміст

1. [Що робимо](#1-що-робимо)
2. [Платформа і збирання](#2-платформа-і-збирання)
3. [Архітектура](#3-архітектура)
4. [Структура репозиторію і власники](#4-структура-репозиторію-і-власники)
5. [Зовнішній протокол: клієнт ↔ сервер (TCP)](#5-зовнішній-протокол-клієнт--сервер-tcp)
6. [Внутрішній протокол: сервер ↔ TallyService (pipe)](#6-внутрішній-протокол-сервер--tallyservice-pipe)
7. [Конкурентність і синхронізація](#7-конкурентність-і-синхронізація)
8. [Файли результатів і журнали](#8-файли-результатів-і-журнали)
9. [Інтерфейси модулів (C++)](#9-інтерфейси-модулів-c)
10. [Правила роботи для людей і AI-агентів](#10-правила-роботи-для-людей-і-ai-агентів)
11. [Етапи](#11-етапи)
12. [Тести T1–T7 і контрольний сценарій](#12-тести-t1t7-і-контрольний-сценарій)
13. [Відповідність Linux ↔ Windows API (для звіту)](#13-відповідність-linux--windows-api-для-звіту)

---

## 1. Що робимо

Сервіс командного мозкового штурму. Фази **IDEAS → VOTING → CLOSED** змінюються автоматично за таймером.
Учасники додають ідеї, голосують і отримують сповіщення без опитування (push-події).

| Процес | Кількість | Роль |
|---|---|---|
| `server` (BoardServer) | 1 | Тримає стан дошки, фази й таймер, обслуговує клієнтів |
| `client` (ParticipantClient) | ≥ 3 (A, B, C) | Інтерактивний або скриптовий учасник |
| `tally` (TallyService) | 1 | Окремий процес: отримує ідеї та бюлетені, рахує рейтинг, пише `ranking.csv` |
| `bench` | 1 | Тестовий клієнт для T7 (N з'єднань L1…LN) |

Одночасно працюють щонайменше **5 PID**: сервер, tally і три клієнти.

**Два механізми IPC:**
1. **TCP loopback** `127.0.0.1:<port>` (за замовчуванням 50707) — клієнти ↔ сервер.
2. **Два анонімні канали (pipe)** — сервер ↔ tally. Сервер сам запускає tally через `fork` + `exec`
   і перенаправляє його stdin/stdout на канали.

Спільна пам'ять не використовується. Обмін через спільний файл не замінює IPC.

---

## 2. Платформа і збирання

- **Цільова ОС: Linux.** У команди різні ОС (macOS, Windows, Linux), тому **всі збирають і запускають проєкт у Docker-контейнері
  `ubuntu:24.04`**. Так у всіх однакові компілятор, API і поведінка. Dockerfile не потрібен: контейнер створюється однією командою.
  Нативно на macOS проєкт не збереться (немає `pipe2`, `/proc`), на Windows — тим паче.
- **Мова:** C++17, тільки стандартна бібліотека і POSIX/Linux API. Жодних Boost, gRPC чи сторонніх бібліотек.
- **Збирання:** CMake ≥ 3.16, GCC.
- **Прапорці:** `-Wall -Wextra -pedantic`, `-O2` для Release. Попередження треба виправляти, а не ігнорувати.

### Docker (однаково для всіх)

Потрібен лише встановлений Docker Desktop (macOS, Windows) або Docker Engine (Linux).
Код лежить на вашому комп'ютері й монтується в контейнер у `/src`, тож редагувати можна у звичному редакторі.

**1. Створити контейнер (один раз)**, з кореня репозиторію.

macOS, Linux, Windows PowerShell:

```bash
docker run -dit --name ideaboard -v "${PWD}:/src" -w /src ubuntu:24.04 bash
```

Windows cmd.exe:

```bash
docker run -dit --name ideaboard -v "%cd%:/src" -w /src ubuntu:24.04 bash
```

**2. Встановити інструменти (один раз):**

```bash
docker exec ideaboard bash -c "apt-get update && apt-get install -y g++ cmake make procps psmisc"
```

**3. Працювати:** відкрити скільки завгодно терміналів у тому самому контейнері (сервер, клієнти A, B, C — кожен у своєму):

```bash
docker exec -it ideaboard bash
```

**Після перезавантаження комп'ютера:**

```bash
docker start ideaboard
```

**Почати з нуля** (видалити контейнер; код на диску не постраждає):

```bash
docker rm -f ideaboard
```

Важливо:
- Усі процеси (server, tally, клієнти, bench) запускаються **в одному контейнері**, бо сервер слухає лише `127.0.0.1`.
- У звіті для T7 середовище зазначаємо як «Docker (ubuntu:24.04) на <ОС хоста>» і вказуємо CPU та RAM хоста.
  Остаточні заміри T7 робить одна людина на одній машині.
- На Windows git не повинен перетворювати LF на CRLF (інакше `.sh`-скрипти не запустяться). Для цього в репозиторії є
  `.gitattributes`. Якщо репозиторій уже склоновано з CRLF: `git config core.autocrlf false`, потім клонувати заново.

### Збирання (усередині контейнера)

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

Зібрані файли: `build/server`, `build/client`, `build/tally`, `build/bench`.

### Запуск (усередині контейнера)

```bash
./build/server --port 50707 --tally ./build/tally --logs logs --results results
```

```bash
./build/client --port 50707 --id A
```

```bash
./build/client --port 50707 --id B --script scenarios/B.txt
```

```bash
./build/bench --port 50707 --clients 10 --probes 50
```

| Програма | Аргументи |
|---|---|
| `server` | `--port N` (обов'язковий), `--tally PATH` (за замовч. `./tally` поруч із сервером), `--logs DIR` (`logs`), `--results DIR` (`results`) |
| `client` | `--port N`, `--id ID` (обов'язкові), `--script FILE` (необов'язковий, див. §5.6) |
| `tally` | Запускає **лише сервер**. Аргументи: `--results DIR --logs DIR`. Вручну не запускати |
| `bench` | `--port N`, `--clients N` (1…10), `--probes K` (50), `--out results/bench.csv` |

Сервер слухає **лише `127.0.0.1`**, ніколи не `0.0.0.0`.

---

## 3. Архітектура

```
 ┌──────────┐  TCP 127.0.0.1:50707   ┌──────────────────────────────┐   pipe cmd (server→tally)   ┌──────────────┐
 │ client A ├───────────────────────►│           server             ├────────────────────────────►│    tally     │
 ├──────────┤◄──── RES / EVT ────────┤  - потік на кожне з'єднання  │                             │ (stdin/stdout│
 │ client B │                        │  - Board (стан + фази)       │◄────────────────────────────┤  на канали)  │
 ├──────────┤                        │  - PhaseTimer (потік)        │   pipe ack (tally→server)   └──────┬───────┘
 │ client C │                        │  - HelperLink (pipe до tally)│                                    │
 └──────────┘                        └──────────────┬───────────────┘                                    ▼
                                                    ▼                                         results/ranking.csv
                                          logs/journal_server.csv
```

Життєвий цикл сесії (одна сесія за запуск сервера):

```
IDLE --START--> IDEAS --(ideas_ms минуло)--> VOTING --(vote_ms минуло)--> CLOSED --(tally порахував)--> результат готовий
```

- Перехід фази виконує **той, хто першим помітив дедлайн**: потік таймера або обробник команди (див. §7).
- Під час переходу в CLOSED сервер копіює ідеї та голоси, передає їх у tally і запитує `TALLY`.
  Коли tally відповів, сервер розсилає `EVT;RESULT_READY`.
- Після CLOSED нову сесію почати не можна (`START` → `ERR;BAD_STATE`). Для нової сесії треба перезапустити сервер.

---

## 4. Структура репозиторію і власники

Кожен файл має **одного власника**. Чужі файли без домовленості не редагуємо (§10).

```
README.md                      усі     контракт; зміни — лише комітом `contract:` за згодою (§10)
CLAUDE.md, AGENTS.md           Назар    короткі інструкції для AI-агентів, посилаються на README
.gitignore, .gitattributes     Назар    (.gitattributes примушує LF — важливо для Windows)
CMakeLists.txt                 Назар    (кожен додає лише свої цілі)
common/
  protocol.hpp / .cpp          Ілля     розбір і формування REQ/RES/EVT, коди помилок, валідація полів
  net.hpp / .cpp               Ілля     LineReader (буфер до LF), send_all/write_all, таймаути через poll
  journal.hpp / .cpp           Ростик   потокобезпечний CSV-журнал
  clock.hpp                    Ростик   now_mono_ms(), now_iso()
server/
  main.cpp                     Назар    аргументи, socket/bind/listen/accept, SIGPIPE ignore, завершення
  connection.hpp / .cpp        Назар    потік з'єднання, HELLO/QUIT, mutex запису, реєстр клієнтів
  board.hpp / .cpp             Назар    стан дошки, правила ADD/VOTE/LIST/RESULTS, фази
  phase_timer.hpp / .cpp       Назар    потік таймера (condition_variable + steady_clock)
  helper_link.hpp / .cpp       Арсен    pipe2 + fork + dup2 + exec, call() з таймаутом, EOF, waitpid
tally/
  main.cpp                     Арсен    цикл читання stdin → ACK у stdout, завершення за END/EOF
  tally.hpp / .cpp             Арсен    чиста логіка підрахунку рейтингу (без I/O), запис ranking.csv
client/
  main.cpp                     Ілля     інтерактивний режим і режим --script, потік читання RES/EVT
bench/
  main.cpp                     Ростик   T7: N з'єднань, 50 PROBE, RTT, CPU/RAM сервера через /proc
scenarios/                     Ростик   A.txt, B.txt, C.txt — контрольний сценарій варіанта
tests/                         Ростик   t1.sh … t6.sh, run_all.sh, merge_logs.sh
docs/                          усі     матеріали для звіту; кожен пише свій розділ
obsidian/                      усі     сховище Obsidian: ролі, журнал прогресу, рішення, нотатки (див. нижче)
logs/  results/  build/        (у .gitignore) створюються під час запуску
```

### Папка `obsidian/`

Це окреме сховище (vault) Obsidian для командних нотаток. Відкрити: Obsidian → *Open folder as vault* → `IdeaBoard-/obsidian`.
Налаштування Obsidian (`obsidian/.obsidian/`) у git не потрапляють — у кожного свої.

| Файл | Що там |
|---|---|
| `Home.md` | Головна сторінка з посиланнями |
| `Ролі.md` | Хто за що відповідає, файли, тести, що пояснює на захисті |
| `Прогрес.md` | Чеклист етапів M0–M4 і **журнал виконаної роботи** (хто, коли, що, коміт) — з нього беремо «власний внесок» у звіт |
| `Рішення.md` | Журнал рішень і змін контракту з датами |
| `Захист/` | Нотатки для підготовки до захисту (контрольні питання по своїй частині) |

`README.md` залишається джерелом правди для контракту. В Obsidian не дублюємо протокол, а посилаємося на README.

### Ролі

| Хто | Зона | Тести, за які відповідає |
|---|---|---|
| **Назар** | `server/` (крім `helper_link`), `CMakeLists.txt`, інтеграція і злиття в `main` | T3 |
| **Ілля** | `common/protocol`, `common/net`, `client/` | T4 |
| **Арсен** | `tally/`, `server/helper_link` | T6 |
| **Ростик** | `common/journal`, `common/clock`, `bench/`, `scenarios/`, `tests/`, збирання звіту | T1, T2, T5, T7, загальний прогін |

---

## 5. Зовнішній протокол: клієнт ↔ сервер (TCP)

### 5.1 Кадрування

- Кодування ASCII/UTF-8. **Одне повідомлення — один рядок, що закінчується `\n` (LF).** Поля розділені `;`.
- Якщо перед LF стоїть `\r`, отримувач його відкидає.
- Поля **не можуть містити** `;`, `\r`, `\n`. У тексті ідеї також заборонено `|` (див. LIST).
- Максимальний розмір: **запит 512 байт**, **відповідь або подія 4096 байт** (разом із LF).
- TCP — це потік байтів: отримувач накопичує дані в буфері й виділяє з нього цілі рядки.
  Один `recv` ≠ одне повідомлення. Часткові `send` дописуємо в циклі (`send_all`).
- Якщо сервер отримав понад 512 байт без LF, він надсилає `RES;0;ERR;BAD_REQUEST`, пише в журнал і закриває з'єднання.

### 5.2 Формат

```
REQ;<request_id>;<client_id>;<OP>[;<arg1>[;<arg2>...]]
RES;<request_id>;OK;<data1>[;<data2>...]
RES;<request_id>;ERR;<ERROR_CODE>
EVT;<event_type>[;<data1>...]
```

| Поле | Правило |
|---|---|
| `request_id` | Ціле додатне число, **строго зростає** в межах з'єднання (1, 2, 3…). RES повторює той самий ID. Якщо ID не зростає → `ERR;BAD_REQUEST`. Якщо запит не вдалося розібрати навіть до ID → `RES;0;ERR;BAD_REQUEST` |
| `client_id` | `A`, `B`, `C` або `L1`…`L10`. Прив'язується до з'єднання першим `HELLO`. У кожному наступному REQ має збігатися з прив'язаним, інакше `ERR;BAD_REQUEST` |
| `OP` | Великими літерами, лише з таблиці §5.3. Невідома операція → `ERR;UNKNOWN_OP` |
| Незавершені запити | **Не більше одного REQ без відповіді на з'єднання.** Клієнт чекає RES, перш ніж надіслати наступний |
| EVT | Може прийти **між будь-якими** RES. Не є відповіддю на запит і не має request_id |

### 5.3 Операції

| Операція | Аргументи | Коли дозволена | Успішна відповідь |
|---|---|---|---|
| `HELLO` | — (ID береться з поля `client_id`) | Першою на з'єднанні, один раз | `RES;n;OK;HELLO;<client_id>;<server_pid>;<phase>` |
| `PROBE` | `token` (1…32 символи `[A-Za-z0-9_-]`) | Будь-коли після HELLO | `RES;n;OK;PROBE;<token>` (token повернув tally) |
| `QUIT` | — | Будь-коли після HELLO | `RES;n;OK;BYE`, після чого сервер закриває з'єднання |
| `START` | `ideas_ms;vote_ms` (кожен 5000…60000) | Фаза `IDLE`, будь-який клієнт | `RES;n;OK;STARTED;<ideas_ms>;<vote_ms>` і `EVT;PHASE;IDEAS;<ideas_ms>` усім |
| `ADD` | `idea_id;text` | Лише `IDEAS` | `RES;n;OK;ADDED;<idea_id>` |
| `VOTE` | `idea_id` | Лише `VOTING` | `RES;n;OK;VOTED;<idea_id>;<votes_left>` |
| `LIST` | — | Будь-коли після HELLO | `RES;n;OK;LIST;<phase>;<count>[;<id>\|<author>\|<text>]...` |
| `RESULTS` | — | `CLOSED` і рейтинг готовий | `RES;n;OK;RESULTS;<total_votes>;<I3=3,I4=2,...>;TOP3=<I3,I4,I1>` |

`phase` у відповідях: `IDLE`, `IDEAS`, `VOTING`, `CLOSED`.

**Правила предметної області:**
- `idea_id`: 1…16 символів `[A-Za-z0-9_]`, наприклад `I1`. Унікальний у межах сесії, інакше `ERR;DUPLICATE`.
- `text`: 1…80 символів, без `;`, `|`, `\r`, `\n`. Пробіли дозволені.
- Не більше **20 ідей** на сесію. 21-ша → `ERR;BUSY`.
- Голос за неіснуючу ідею → `ERR;NOT_FOUND`.
- Кожен клієнт має до **3 голосів за різні ідеї**. Повторний голос за ту саму ідею → `ERR;DUPLICATE`. Четвертий голос → `ERR;CONFLICT`.
- Голосувати за власну ідею дозволено.
- Рейтинг: спершу більше голосів; при однаковій кількості — `idea_id` за зростанням (побайтове порівняння рядків).
  У рейтинг входять **усі** ідеї, зокрема ті, що мають 0 голосів.
- `RESULTS` у фазах `IDLE`/`IDEAS`/`VOTING` → `ERR;BAD_STATE`. У `CLOSED`, поки tally ще рахує → `ERR;BUSY`. Якщо tally впав → `ERR;HELPER_ERROR`.
- Відхилена операція **не змінює стан**.

### 5.4 Події (push)

| Подія | Коли | Кому |
|---|---|---|
| `EVT;PHASE;IDEAS;<ideas_ms>` | Після START | Усім підключеним клієнтам після HELLO |
| `EVT;PHASE;VOTING;<vote_ms>` | Минув дедлайн IDEAS | Усім |
| `EVT;PHASE;CLOSED;0` | Минув дедлайн VOTING | Усім |
| `EVT;RESULT_READY;<ideas_count>;<total_votes>` | Tally повернув рейтинг | Усім |
| `EVT;RESULT_FAILED;HELPER_ERROR` | Tally не відповів або впав під час підрахунку | Усім |

Кожна подія надсилається **рівно один раз** на кожен перехід.

### 5.5 Коди помилок

| Код | Ситуація |
|---|---|
| `BAD_REQUEST` | Неправильний формат, кількість аргументів, діапазон, довжина, недопустимі символи, request_id не зростає, client_id не збігається з прив'язаним |
| `UNKNOWN_OP` | Невідома операція |
| `NOT_FOUND` | Голос за ідею, якої немає |
| `CONFLICT` | Вичерпано ліміт у 3 голоси |
| `BAD_STATE` | Операція недоступна в поточній фазі; будь-яка операція до HELLO; повторний HELLO; START не з IDLE |
| `DUPLICATE` | ID ідеї вже існує; повторний голос за ту саму ідею; HELLO з ID, який уже зайнятий іншим з'єднанням |
| `HELPER_ERROR` | Tally недоступний або не відповів за таймаут (PROBE, RESULTS) |
| `BUSY` | Ліміт ідей; рейтинг ще рахується; понад 16 з'єднань (тоді `RES;0;ERR;BUSY` і з'єднання закривається) |

### 5.6 Клієнт: введення користувача і режим скрипту

Після підключення клієнт **сам надсилає HELLO**. Далі користувач вводить команди без `REQ` та ID:

```
START 20000 20000
ADD I1 Зробити темну тему
VOTE I3
LIST
RESULTS
PROBE abc123
QUIT
```

Для `ADD` усе після `idea_id` до кінця рядка вважається текстом. Клієнт сам підставляє `request_id` і `client_id`.

**Вивід клієнта** (саме його розбирають тести): кожен відправлений рядок друкується з префіксом `> `,
кожен отриманий — з префіксом `< `, у сирому вигляді протоколу. Діагностика йде в stderr.

```
> REQ;3;A;ADD;I1;Зробити темну тему
< RES;3;OK;ADDED;I1
< EVT;PHASE;VOTING;20000
```

**Режим `--script FILE`:** клієнт виконує рядки файлу по одному й чекає RES на кожен. Службові рядки:

| Рядок | Значення |
|---|---|
| `# коментар` | Пропускається |
| `@wait <EVT_TYPE> [<arg1>] [timeout_ms]` | Чекати на подію, наприклад `@wait PHASE VOTING 70000`. Якщо така подія вже прийшла раніше на цьому з'єднанні — продовжити одразу. Для `PHASE` умова виконана також, якщо поточна фаза (з відповіді HELLO або з останнього `EVT;PHASE`) уже дорівнює потрібній. Таймаут за замовчуванням 70000 мс; після таймауту → код виходу 2 |
| `@quit_hard` | Закрити сокет **без** QUIT (для T5) |

Наприкінці скрипту клієнт надсилає `QUIT`, якщо `@quit_hard` не було. Код виходу 0 — усі рядки виконано.
**`sleep` для синхронізації не використовуємо** — лише `@wait` на справжню подію.

Таймаут очікування RES: 10 с для `PROBE`, 5 с для решти. Після таймауту клієнт друкує `! TIMEOUT <request_id>`
і вважає результат **невідомим** (не повторює запит автоматично).

---

## 6. Внутрішній протокол: сервер ↔ TallyService (pipe)

### 6.1 Канали

- Сервер створює два канали через `pipe2(..., O_CLOEXEC)`: **cmd** (сервер → tally) і **ack** (tally → сервер).
- У дочірньому процесі: `dup2(cmd[0], STDIN_FILENO)`, `dup2(ack[1], STDOUT_FILENO)`, закрити всі чотири оригінальні кінці,
  `execv(tally_path, ...)`; якщо exec не вдався → `_exit(127)`. stderr успадковується від сервера (для діагностики).
- У батьківському процесі закрити `cmd[0]` і `ack[1]`, залишити `cmd[1]` (запис) і `ack[0]` (читання).
- Сервер ігнорує `SIGPIPE` і обробляє `EPIPE`.
- Після кожної відповіді tally робить `fflush(stdout)` (або пише напряму через `write`).

### 6.2 Формат

Той самий: рядки, `;`, LF, до 4096 байт.

```
CMD;<seq>;<OP>[;<args>...]          сервер → tally
ACK;<seq>;OK[;<data>...]            tally → сервер
ACK;<seq>;ERR;<code>                tally → сервер
```

`seq` строго зростає з 1. **Одночасно в роботі лише одна команда** (обмін серіалізує `HelperLink::call` під власним mutex).

| Команда | Аргументи | ACK при успіху |
|---|---|---|
| `PING` | — | `ACK;s;OK;READY;<tally_pid>` (рукостискання одразу після запуску; таймаут 3 с) |
| `PROBE` | `token` | `ACK;s;OK;<token>` |
| `BEGIN` | — | `ACK;s;OK` (очистити ідеї й голоси) |
| `IDEA` | `idea_id;author;text` | `ACK;s;OK` |
| `VOTE` | `client_id;idea_id` | `ACK;s;OK` |
| `TALLY` | — | `ACK;s;OK;<total_votes>;<I3=3,I4=2,I1=1,I2=1>;<I3,I4,I1>`, і `ranking.csv` уже записано |
| `END` | — | `ACK;s;OK;BYE`, після чого tally завершується з кодом 0 |

Помилки tally: `BAD_REQUEST` (поганий рядок), `UNKNOWN_OP`, `DUPLICATE` (повторна IDEA). Сервер передає tally лише
перевірені дані, тож у нормальному сценарії помилок не буває.

### 6.3 Коли сервер звертається до tally

- Під час запуску: `PING`. Якщо рукостискання не вдалося, сервер працює далі, але `alive() == false`.
- На кожен `PROBE` клієнта: `CMD;s;PROBE;<token>`, таймаут 10 с.
- Під час переходу в CLOSED (у потоці таймера або у того, хто виконав перехід), **без утримання mutex дошки**:
  `BEGIN`, потім `IDEA` × кількість ідей, `VOTE` × кількість голосів, потім `TALLY`. Таймаут 5 с на кожну команду.
- Під час завершення сервера: `END`, закрити `cmd[1]`, дочитати `ack[0]` до EOF, `waitpid`.

### 6.4 Збій tally

- EOF на `ack[0]`, `EPIPE` під час запису або таймаут → `HelperLink` позначає себе мертвим (`alive() == false`), пише в журнал і
  забирає процес через `waitpid(WNOHANG)`.
- Після цього всі залежні операції повертають `ERR;HELPER_ERROR` (PROBE, RESULTS). Інші операції (ADD, VOTE, LIST) працюють далі.
- Автоматичного перезапуску tally немає.
- Tally завершується сам, якщо отримав EOF на stdin (сервер помер або закрив канал).

---

## 7. Конкурентність і синхронізація

- **Модель: окремий потік на кожне з'єднання** (`std::thread`). Максимум 16 з'єднань.
- **Три окремі mutex, кожен для своєї частини:**
  1. `Board::mtx` — стан дошки (фаза, дедлайни, ідеї, голоси, рейтинг).
  2. `Connection::write_mtx` — запис у конкретний сокет (RES і EVT з різних потоків не перемішуються).
  3. `HelperLink::mtx` — один запит до tally в роботі.
- **Під `Board::mtx` не робимо жодного I/O:** ні send, ні read, ні звернень до tally. Під mutex лише змінюємо стан і
  копіюємо потрібні дані, а розсилаємо вже після unlock.
- Порядок захоплення, якщо треба кілька: `Board::mtx` → реєстр клієнтів → `write_mtx`. `HelperLink::mtx` ніколи не
  захоплюється разом із `Board::mtx`.
- **Таймер:** окремий потік чекає `cv.wait_until(deadline)` на `std::chrono::steady_clock` (монотонний годинник).
- **Дедлайн перевіряється і в обробниках команд:** кожна команда спершу викликає `board.advance_if_expired(now)`.
  Тому ADD, що прийшов через 1 мс після дедлайну IDEAS, отримає `BAD_STATE`, навіть якщо таймер ще не прокинувся.
- `advance_if_expired` повертає список переходів, які **саме цей виклик** виконав. Розсилає EVT і запускає підрахунок у tally
  лише той, хто виконав перехід. Так кожна подія йде рівно один раз.
- **Розрив клієнта** (`recv` повернув 0 або -1): звільнити `client_id`, прибрати з реєстру, записати в журнал. Ідеї та голоси
  цього клієнта залишаються.
- Клієнтські процеси примусово не зупиняємо. `sleep` для узгодження стану не використовуємо.

---

## 8. Файли результатів і журнали

### `results/ranking.csv` (пише tally на `TALLY`)

```
rank,idea_id,author,votes,top3,text
1,I3,B,3,yes,"..."
2,I4,C,2,yes,"..."
3,I1,A,1,yes,"..."
4,I2,B,1,no,"..."
```

Текст береться в лапки, лапки всередині подвоюються (`""`).

### Журнали `logs/journal_<role>[_<id>].csv` (модуль `common/journal`)

Кожен процес пише у свій файл: `journal_server.csv`, `journal_tally.csv`, `journal_client_A.csv`, `journal_bench.csv`.
`tests/merge_logs.sh` об'єднує їх і сортує за `mono_ms`.

```
time_iso,mono_ms,pid,role,client_id,ref,op,result
2026-12-02T21:30:01.123,1532.004,4121,server,A,REQ:3,ADD,OK
2026-12-02T21:30:21.000,21409.551,4121,server,-,EVT,PHASE,VOTING
2026-12-02T21:30:41.010,41419.002,4125,tally,-,CMD:12,TALLY,OK
```

- `role`: `server`, `client`, `tally`, `bench`.
- `ref`: `REQ:<request_id>`, `CMD:<seq>`, `EVT` або `-`.
- `result`: `OK`, `ERR:<CODE>`, `CONNECT`, `DISCONNECT`, `EOF`, `TIMEOUT` тощо.
- У журнал записуємо: підключення й розриви, кожен REQ і результат, кожен EVT, кожну CMD до tally, запуск і завершення процесів з PID.

---

## 9. Інтерфейси модулів (C++)

Сигнатури, на які можуть спиратися інші ще до того, як реалізацію написано. Змінювати їх — лише через §10.

```cpp
// common/protocol.hpp — Ілля
namespace proto {
constexpr std::size_t kMaxRequest  = 512;
constexpr std::size_t kMaxResponse = 4096;

enum class Err { BAD_REQUEST, UNKNOWN_OP, NOT_FOUND, CONFLICT, BAD_STATE, DUPLICATE, HELPER_ERROR, BUSY };
const char* to_string(Err e);

struct Request {
    std::uint64_t id = 0;
    std::string client;                 // client_id
    std::string op;                     // HELLO, PROBE, ...
    std::vector<std::string> args;
};

std::vector<std::string> split(std::string_view line, char sep);   // без LF
bool is_valid_field(std::string_view s);                           // немає ';', '\r', '\n'
// Розбирає рядок REQ (без LF). Перевіряє лише формат; правила операцій перевіряє Board.
std::optional<Request> parse_request(std::string_view line, Err& err);

std::string make_ok (std::uint64_t id, const std::vector<std::string>& data);  // повертає рядок з LF
std::string make_err(std::uint64_t id, Err e);
std::string make_evt(std::string_view type, const std::vector<std::string>& data);
std::string make_req(std::uint64_t id, std::string_view client, std::string_view op,
                     const std::vector<std::string>& args);
}

// common/net.hpp — Ілля
namespace net {
enum class ReadStatus { Line, Eof, Error, TooLong, Timeout };
class LineReader {                      // працює і з сокетом, і з pipe (через read)
public:
    LineReader(int fd, std::size_t max_line);
    ReadStatus next(std::string& out, int timeout_ms = -1);   // out без '\n' і без кінцевого '\r'
};
bool send_all(int sock, std::string_view data);    // send(..., MSG_NOSIGNAL), повтор при EINTR і частковому записі
bool write_all(int fd, std::string_view data);     // write() для pipe, повтор при EINTR і частковому записі
}

// common/journal.hpp — Ростик
namespace journal {
void init(const std::string& path, const std::string& role);   // відкриває CSV, пише заголовок
void log(std::string_view client_id, std::string_view ref,
         std::string_view op, std::string_view result);         // потокобезпечно, flush після кожного запису
}

// common/clock.hpp — Ростик
double now_mono_ms();       // steady_clock від старту процесу
std::string now_iso();      // локальний час з мілісекундами

// server/helper_link.hpp — Арсен
class HelperLink {
public:
    struct Reply {
        bool ok = false;
        std::vector<std::string> data;   // поля після OK
        std::string err;                 // код помилки tally або "HELPER_ERROR"
    };
    bool  start(const std::string& tally_path, const std::vector<std::string>& args); // pipe2+fork+exec+PING
    Reply call(std::string_view op, const std::vector<std::string>& args, int timeout_ms);
    bool  alive() const;
    pid_t pid() const;
    void  stop();                        // END, закрити кінці, waitpid; можна викликати повторно
};

// tally/tally.hpp — Арсен (чиста логіка, без I/O)
struct Idea { std::string id, author, text; };
struct RankRow { int rank; std::string id; int votes; };
std::vector<RankRow> compute_ranking(const std::vector<Idea>& ideas,
                                     const std::vector<std::pair<std::string, std::string>>& votes); // (client, idea)
```

`server/board.hpp` і `server/connection.hpp` — внутрішня справа Назара, інші модулі від них не залежать.

---

## 10. Правила роботи для людей і AI-агентів

**Агенте, прочитай це перш ніж писати код.**

1. **Прочитай README повністю.** Протокол, коди помилок і формати файлів беруться лише звідси. Нічого не вигадуй поверх них.
2. **Редагуй лише файли своєї зони** (§4). Якщо потрібна зміна в чужому файлі — опиши її в PR або issue для власника,
   або залиш `// TODO(<власник>): ...` у своєму коді. Не «виправляй заодно» чужий модуль.
3. **Контракт змінюється лише окремим комітом у README** з префіксом `contract:` і після згоди команди. Код під нову
   версію контракту — наступними комітами.
4. **Залежності:** лише стандартна бібліотека C++17 і POSIX/Linux API. Жодних сторонніх бібліотек.
5. **Перевіряй кожен системний виклик.** Повторюй операцію при `EINTR`, дописуй часткові `read`/`write`/`send`/`recv`,
   закривай усі дескриптори на всіх шляхах виходу. Зберігай `errno` одразу після невдалого виклику.
6. **Не тримай `Board::mtx` під час I/O.** Не використовуй `sleep` для синхронізації. Час — тільки `steady_clock`.
7. **Журналюй через `common/journal`**, а не через `printf` у файл.
8. **Код має бути зрозумілим власнику:** на захисті кожен пояснює свій код і змінює його на вимогу викладача.
   Без зайвих абстракцій і шаблонної магії. Короткі коментарі українською біля системних викликів вітаються.
9. **Перед PR:** проєкт збирається без попереджень, `tests/run_all.sh` проходить (щойно він з'явиться),
   контрольний сценарій не зламано.
10. Не додавай у репозиторій `build/`, `logs/`, `results/`, бінарники, секрети.
11. **Після кожної завершеної задачі допиши рядок у `obsidian/Прогрес.md`** (розділ «Журнал») і за потреби відміть
    пункт у чеклисті етапів. Формат рядка: `| YYYY-MM-DD | Ім'я | зона | що зроблено | коміт або PR |`.
    Нові рядки додаються в кінець таблиці, старі не редагуються. Якщо змінився контракт — ще й рядок у `obsidian/Рішення.md`.
12. Агент **не змінює** `obsidian/Ролі.md` без прямого прохання людини.

### Git

- `main` завжди збирається. Пряме проштовхування в `main` — лише для правок README за згодою.
- Гілки: `nazar/<тема>`, `illia/<тема>`, `arsen/<тема>`, `rostyk/<тема>`.
- Зливаємо через PR. Злиття робить Назар після того, як хтось із команди переглянув PR.
- Повідомлення комітів: `<зона>: <що зроблено>`, наприклад `server: фаза VOTING за таймером`, `tally: PROBE ACK`,
  `contract: додано EVT;RESULT_FAILED`.

---

## 11. Етапи

| Етап | Що готово | Хто |
|---|---|---|
| **M0. Каркас** | `CMakeLists.txt`, порожні цілі, `common/protocol` + `common/net` + `common/journal` з робочими функціями | Назар, Ілля, Ростик |
| **M1. Наскрізний IPC** | Сервер приймає 3 клієнти, HELLO/PROBE/QUIT, PROBE проходить через tally по pipe, видно 5 PID → **T1** | усі |
| **M2. IdeaBoard** | START, фази за таймером, ADD/VOTE/LIST/RESULTS, EVT, підрахунок у tally, `ranking.csv` → **T2, T3** | Назар, Арсен, Ілля (скрипти клієнта) |
| **M3. Помилки** | Валідація, розрив клієнта, смерть tally, коректне завершення → **T4, T5, T6** | усі |
| **M4. Продуктивність і звіт** | `bench`, таблиця для N = 1, 5, 10 → **T7**, звіт, демонстрація | Ростик + кожен свій розділ |

Перший пріоритет — `common/protocol` і `common/net` (Ілля): від них залежать усі інші. Поки їх немає, інші пишуть
логіку без I/O (Board, `compute_ranking`) і спираються на сигнатури з §9.

---

## 12. Тести T1–T7 і контрольний сценарій

### Контрольний сценарій варіанта (T2)

Для автоматичного прогону сесія 20 с + 20 с; для ручного введення можна збільшити.

| Крок | A | B | C |
|---|---|---|---|
| 1 | `START 20000 20000`, `ADD I1 ...` | `@wait PHASE IDEAS`, `ADD I2 ...`, `ADD I3 ...` | `@wait PHASE IDEAS`, `ADD I4 ...` |
| 2 | `@wait PHASE VOTING`, `VOTE I1`, `VOTE I3` | `@wait PHASE VOTING`, `VOTE I2`, `VOTE I3`, `VOTE I4` | `@wait PHASE VOTING`, `VOTE I3`, `VOTE I4`, `VOTE I3` → `ERR;DUPLICATE` |
| 3 | `@wait RESULT_READY`, `RESULTS` | `@wait RESULT_READY` | `@wait RESULT_READY` |
| 4 | `VOTE I1` → `ERR;BAD_STATE` | | |

Очікуваний результат: `RES;n;OK;RESULTS;7;I3=3,I4=2,I1=1,I2=1;TOP3=I3,I4,I1`.
`ranking.csv`: 4 ідеї, 7 голосів, повний рейтинг і топ-3. I1 і I2 мають по 1 голосу, тому I1 стоїть вище за ID.

Скрипти лежать у `scenarios/A.txt`, `B.txt`, `C.txt`. Скрипт прогону запускає B і C першими, A — останнім.
Навіть якщо A встигне надіслати START раніше, `@wait PHASE IDEAS` у B і C не зависне: фазу IDEAS вони побачать у відповіді на HELLO.

### Інтеграційні тести

| Тест | Що демонструємо | Як перевіряємо |
|---|---|---|
| **T1. IPC** | A, B, C підключені одночасно. PROBE від кожного проходить через сервер і tally, відповідь містить той самий token | `ps` з PID усіх 5 процесів; у журналах сервера і tally видно `PROBE` з однаковими token |
| **T2. Сценарій** | Контрольний сценарій вище | Вивід клієнтів збігається з очікуваним, `ranking.csv` правильний |
| **T3. Конкурентність** | A і B майже одночасно надсилають ADD/VOTE, C у цей час робить LIST або PROBE | Стан узгоджений: кількість ідей і голосів у LIST/RESULTS збігається з журналом |
| **T4. Валідація** | Невідома операція, поганий аргумент, текст > 80, повторний `idea_id`, рядок > 512 байт | Сервер повертає відповідні `ERR`, інші сесії працюють далі |
| **T5. Розрив** | Клієнт закривається без QUIT (`@quit_hard` або `kill` власного клієнта) | У журналі сервера `DISCONNECT`, ID звільнено (можна знову HELLO з тим самим ID), інші клієнти працюють |
| **T6. Помічник** | `kill` процесу tally під час роботи, потім PROBE або RESULTS | `ERR;HELPER_ERROR` протягом таймауту, без зависань; сервер і клієнти живі |
| **T7. Навантаження** | `bench` для N = 1, 5, 10: кожне з'єднання робить 50 PROBE послідовно | Таблиця нижче |

### T7: методика

- Збірка Release (`-O2`). Записати ОС, CPU, обсяг RAM, компілятор і середовище (нативно/VM/WSL/Docker).
- `bench` відкриває N з'єднань з ID `L1…LN` (кожне у своєму потоці), робить HELLO, потім **після того як усі підключились**
  запускає відлік. Кожне з'єднання надсилає 50 PROBE з різними token, наступний — лише після відповіді на попередній.
- RTT вимірюється через `steady_clock` від надсилання до отримання повного рядка відповіді. HELLO/QUIT не враховуються.
- CPU сервера: `utime + stime` з `/proc/<server_pid>/stat` на початку і в кінці серії (`server_pid` береться з відповіді на HELLO).
  RAM: `VmRSS` з `/proc/<server_pid>/status` після серії, до відключення клієнтів.
- Перед кожним N стан сервера однаковий (свіжий запуск сервера).
- `bench` дописує рядок у `results/bench.csv`:

```
N,S,E,T_s,rtt_avg_ms,throughput_rps,cpu_ms,ram_kb
```

| N | S/E | T, с | RTT сер., мс | S/T, зап./с | CPU, мс | RAM, КБ |
|---|---|---|---|---|---|---|
| 1 | __/__ | | | | | |
| 5 | __/__ | | | | | |
| 10 | __/__ | | | | | |

Питання для висновків: як RTT і пропускна здатність залежать від N; чи стає вузьким місцем один tally,
до якого всі PROBE йдуть по черзі; чи змінюється RSS сервера.

---

## 13. Відповідність Linux ↔ Windows API (для звіту)

Реалізація — лише Linux. Порівняння з Windows обов'язкове у звіті.

| Що робимо | Linux (наша реалізація) | Windows-аналог |
|---|---|---|
| Анонімний канал | `pipe2(fd, O_CLOEXEC)` | `CreatePipe` + `SetHandleInformation(..., HANDLE_FLAG_INHERIT, 0)` |
| Запуск помічника з перенаправленням | `fork` + `dup2` + `execv` | `CreateProcessW` + `STARTUPINFOW` з `STARTF_USESTDHANDLES`, `bInheritHandles = TRUE` |
| Читання й запис каналу | `read` / `write` | `ReadFile` / `WriteFile` |
| Завершення помічника | `waitpid` + `WIFEXITED` / `WEXITSTATUS` | `WaitForSingleObject` + `GetExitCodeProcess` |
| Закрити дескриптор | `close` | `CloseHandle` |
| Сокети | `socket`/`bind`/`listen`/`accept`/`connect`/`send`/`recv`, `close` | Те саме через Winsock + `WSAStartup`/`WSACleanup`, `closesocket` |
| Помилки сокетів | `errno` | `WSAGetLastError()` |
| Розрив під час запису | `SIGPIPE` / `EPIPE`, `MSG_NOSIGNAL` | `ERROR_BROKEN_PIPE`, `ERROR_NO_DATA` |
| Очікування з таймаутом | `poll` | `WSAPoll` (сокети), `WaitForSingleObject` / overlapped I/O (канали) |
| Потоки | `std::thread` (pthread) | `std::thread` (`CreateThread`) |
| Монотонний час | `clock_gettime(CLOCK_MONOTONIC)` / `steady_clock` | `QueryPerformanceCounter` / `steady_clock` |
| CPU процесу | `/proc/<pid>/stat` або `clock_gettime(CLOCK_PROCESS_CPUTIME_ID)` | `GetProcessTimes` |
| Пам'ять процесу | `VmRSS` у `/proc/<pid>/status` | `GetProcessMemoryInfo` → `WorkingSetSize` |
