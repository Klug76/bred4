# Сборка bred4 (tty-редактор br4) на Linux (CentOS 7)

Исходники: на шаре рядом с этим текстом лежат `bred4-src.tar.gz` (снимок
`main`) и `unpack_bred4.sh`. Распаковщик кладёт дерево на **локальный
диск** (не на шару: SMB-сервер создаёт `._*` рядом с каждым файлом):

```
sh /netdir/files/bred4/unpack_bred4.sh          # → ~/bred4-src
sh /netdir/files/bred4/unpack_bred4.sh ~/src    # свой каталог
```

Релизный ассет `bred4-<версия>-linux-x86_64.tar.gz` (tty `br4`) собирается
workflow'ом на Ubuntu 22.04 и требует glibc >= 2.35 (Ubuntu 22.04+/Debian
12+; максимум символов в бинарнике — GLIBC_2.34). Debug-артефакт
`br4-linux-x64` из `linux-core.yml` собран на закреплённом Ubuntu 24.04
(`runs-on: ubuntu-24.04`) и требует glibc >= 2.34. На CentOS 7 (glibc 2.17)
оба не запустятся, поэтому собираем локально.

## 0. Проверить окружение

```
gcc --version        # нужен >= 8 (проект на C17); в базовой системе 4.8.5
cmake --version      # нужен >= 3.28; в базовой системе 2.8.12
ldd --version        # glibc 2.17 — этого достаточно, новее 2.17 в коде нет
python3 --version    # понадобится для установки cmake/ninja через pip
```

## 1. Репозитории CentOS 7 (EOL: зеркала переехали в vault)

```
sudo sed -i 's|^mirrorlist=|#mirrorlist=|g' /etc/yum.repos.d/CentOS-*.repo
sudo sed -i 's|^#baseurl=http://mirror.centos.org|baseurl=http://vault.centos.org|g' /etc/yum.repos.d/CentOS-*.repo
sudo sed -i 's|\$releasever|7.9.2009|g' /etc/yum.repos.d/CentOS-*.repo
sudo yum clean all && sudo yum makecache
```

## 2. GCC 8 (devtoolset)

```
sudo yum install -y centos-release-scl
# репозиторий SCL тоже указывает на vault — повторить замену для его файла:
sudo sed -i 's|^mirrorlist=|#mirrorlist=|g; s|^#baseurl=http://mirror.centos.org|baseurl=http://vault.centos.org|g; s|\$releasever|7.9.2009|g' /etc/yum.repos.d/CentOS-SCLo-scl-rh.repo
sudo yum install -y devtoolset-8-gcc devtoolset-8-gcc-c++ devtoolset-8-binutils
```

GCC 8 — минимально достаточный для C17; если уже стоит devtoolset-8,
этот шаг пропускается.

Если `centos-release-scl` не ставится: файл репозитория можно создать вручную —

```
sudo tee /etc/yum.repos.d/CentOS-SCLo-scl-rh.repo >/dev/null <<'EOF'
[centos-sclo-rh]
name=CentOS-7.9.2009 - SCLo rh
baseurl=http://vault.centos.org/7.9.2009/sclo/x86_64/rh/
gpgcheck=1
enabled=1
gpgkey=file:///etc/pki/rpm-gpg/RPM-GPG-KEY-CentOS-SIG-SCLo
EOF
```

## 3. CMake >= 3.28 и (опционально) Ninja

```
sudo yum install -y python3
python3 -m pip install --user "cmake>=3.28"
python3 -m pip install --user ninja        # необязательно, можно собирать make
```

Ставится в `~/.local/bin` — добавить в PATH (см. ниже). Если pip-колесо не
встаёт, альтернатива — официальный архив CMake 3.28.3 с GitHub releases
(`cmake-3.28.3-linux-x86_64.tar.gz`, распаковать в `~/.local`).

## 4. Сборка

```
cd ~/bred4-src
scl enable devtoolset-8 bash               # или: source /opt/rh/devtoolset-8/enable
export PATH="$HOME/.local/bin:$PATH"
./build.sh Release                         # configure + build + smoke test
```

`build.sh` — unix-аналог `build.bat`: Debug собирается в `build/`, Release —
в `build/Release/`, Ninja используется при наличии, в конце гоняется
`test_core`. Ручной путь, если нужен контроль:

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel $(nproc)
```

Требования к генератору нет: Swift/mac-цели на Linux не собираются.
Debug (для отладочных трасс) — `./build.sh Debug`, бинарник будет ~6 МБ
вместо ~1 МБ.

## 5. Тесты (headless, без терминала)

```
ctest --test-dir build -LE perf --output-on-failure
```

Ожидается 64/64 блокирующих (65 записей с perf; тот же набор, что гоняет CI:
core 61, slow 3, perf 1; санитайзеры — отдельные джобы `linux-core.yml`).

## 6. Запуск

```
./build/br4 путь/к/файлу
```

Headless-печать (без терминала, win `--print` паритет): `./build/br4
--print файл --printer <имя>` — задание в CUPS; без `--printer` —
принтер по умолчанию; `--out <pdf>` — свой PDF (можно без принтера);
`--pages A|A-B|A-`, `--syntax-colors/--no-syntax-colors`,
`--page-numbers/--no-page-numbers`,
`--encoding …`, `--paper a4|letter|legal`, `--orientation
portrait|landscape`, `--font-pt N`, `--margin-x-mm/--margin-y-mm N`;
exit 0/1. Строки MRU/settings CLI не читает и не пишет.

Живая проверка — по чек-листу `docs/notes/handoff_tty_t4_2026-11-21.md` §6:
F-клавиши (в т.ч. `TERM=linux` — для консоли F1–F5 идут как `ESC[[A..E`),
мышь, Alt+Enter, F6-сплит, F9/F10-меню, палитра в xterm/VTE.

## 7. Установка (аналог make install)

```
# скрипт-обёртка: Release-дерево приоритетнее, по умолчанию ~/.local
./install.sh                  # → ~/.local/bin/br4
sudo ./install.sh /usr/local  # → /usr/local/bin/br4

# напрямую
cmake --install build --prefix "$HOME/.local"
```

Также есть `./clean.sh` — сносит `build/` (Debug и Release-дерево).

Устанавливается только `br4`; ассетов и прочих файлов ему не нужно —
настройки он держит в `${XDG_CONFIG_HOME:-$HOME/.config}/bred4/settings.ini`
(секции `[tty]` и `[print]`, остальные секции файла не трогает; шрифт печати
встроен в бинарник). GUI-цели в установку
не входят: они распространяются своими платформенными путями (Windows —
`bred4.exe`, macOS — `.app`).

## 8. Если что-то не собирается

Сначала собрать сразу все ошибки (make продолжит после первой):

```
cmake --build build -- -k 2>&1 | grep -E "error:" | sort -u
```

Затем прислать:

```
gcc --version; cmake --version; ldd --version | head -1
cmake --build build 2>&1 | tail -40
```

## 9. Обновления

Два пути.

**Патч на существующее дерево** (быстро): рядом с архивом лежит
`fix-*.patch` и `apply_fix.sh` — применяет все патчи из своего каталога,
через `git apply` при наличии git и через `patch -p1 -F0` без него
(строго, без fuzz); уже применённые пропускает (`already applied`), а
патч, не совпавший с деревом, помечает `DOES NOT APPLY` с причиной —
тогда берите свежий архив.

```
sh /netdir/files/bred4/apply_fix.sh            # → ~/bred4-src
sh /netdir/files/bred4/apply_fix.sh ~/bred4-src
cd ~/bred4-src && ./build.sh Release
```

**Новый архив** (когда изменений много): распаковать в отдельный каталог
и собрать заново:

```
sh /netdir/files/bred4/unpack_bred4.sh ~/bred4-src-new
```

Если на машине есть сеть, удобнее клонировать репозиторий (публичный;
для push — personal access token, scope `repo`):

```
git clone https://github.com/Klug76/bred4.git
```

Дальше — обычный `git pull`. **После переписывания истории 2026-12-11
(прунинг старых lex-таблиц) старые клоны `git pull` не обновят:**
переклонировать либо выполнить `git fetch origin`, `git reset --hard
origin/main`, `git fetch --tags --force`. Git 1.8.3.1 с GitHub по HTTPS
обычно работает
(TLS 1.2); при `SSL connect error` обновить git/curl-nss.

## 10. mc: br4 как редактор вместо mcedit

Готовый скрипт — `mc_br4_setup.sh` в корне дерева. Запускать от своего
пользователя, после `./install.sh`, **при закрытом mc** (mc перезаписывает
свой ini при выходе):

```
./mc_br4_setup.sh
```

Что делает (идемпотентно, с бэкапом `<ini>.bak` при правке):

- в ini Midnight Commander (`~/.config/mc/ini`, точный путь — `mc -F`)
  ставит `use_internal_edit=false` в секции `[Midnight-Commander]`
  (в старых сборках секция могла называться `[Misc]`);
- добавляет `export EDITOR=br4` в rc-файл текущего шелла
  (zsh → `~/.zshrc`, bash → `~/.bashrc`, иначе `~/.profile`);
- предупреждает, если `br4` не в PATH.

Если F4 открывает **vi**, значит mc перешёл на внешний редактор, но не
видит `EDITOR`: либо login-shell bash читает `~/.bash_profile` (а не
только `~/.bashrc`), либо сама сессия стартовала до правки rc (частая
причина — долгоживущий tmux/screen, который держит старое окружение),
либо `br4` нет в PATH у mc. В текущей сессии лечится `export EDITOR=br4`
перед запуском mc или `exec bash -l`; в tmux — перезапуск сервера/сессии.
Скрипт можно запускать **sourced** — тогда он экспортирует `EDITOR` в
текущий шелл сам (обычный `sh script` этого не может по природе Unix):

```
. /netdir/files/bred4/mc_br4_setup.sh      # bash/zsh: и настройка, и текущий шелл
``` Скрипт `check_mc_setup.sh` рядом
показывает шелл, PATH, `use_internal_edit`, rc-файлы и что увидит свежий
login/interactive shell:

```
sh /netdir/files/bred4/check_mc_setup.sh
```

Вернуть встроенный mcedit: `sh mc_mcedit_setup.sh` — ставит
`use_internal_edit=true` (rc-файлы не трогает; `--clean-rc` дополнительно
убирает добавленные строки `export EDITOR=br4`). Оба скрипта идемпотентны
и работают при закрытом mc.

После перезапуска mc: F4 (и пункт меню Edit) открывает br4, F3 остаётся
внутренним просмотрщиком. Ручной эквивалент — `use_internal_edit=false`
в `[Midnight-Commander]` + `EDITOR=br4` в окружении (mc вызывает
`$EDITOR`); точечно по типам файлов можно `Edit=br4 %f` в `mc.ext`, но
глобальный способ надёжнее.

## Чего заведомо не будет на Linux

- GUI (Win32/macOS-слои не собираются);
- perf-тесты (mac-only);
- всё, что помечено `perf` в ctest.
