# Сборка под Альт Рабочая станция 10.4

Рецепт рассчитан на Linux x86-64 с GCC, binutils, Docker, curl и Rust. Команды запускаются из корня репозитория. Сборка проверялась на Debian 13. Для создания архива нужны Python 3.11+, тексты стандартных лицензий Debian и уведомления из дистрибутива Rust. Для упаковки RPM использован rpmbuild 4.20.

```sh
sh packaging/alt104.sh
mkdir -p target/rpm/{BUILD,RPMS,SOURCES,SPECS,SRPMS}
python3 packaging/bundle.py target/rpm/SOURCES
rpmbuild -bb --define "_topdir $PWD/target/rpm" --define "_buildhost builder" packaging/rusty-office.spec
sh packaging/check-rpm.sh target/rpm/RPMS/x86_64/*.rpm
```

Для воспроизводимости скрипт обращается к [официальному ISO](https://ftp.altlinux.org/pub/distributions/ALTLinux/p10/images/workstation/x86_64/) по диапазонам HTTP. Из него нужны пять пакетов glibc и libgcc1 общим объёмом около 2 МиБ. Сверяются SHA-256 полученных фрагментов. Полная подпись ISO этой проверкой не удостоверяется. RPM распаковываются в отдельный каталог без установки в хост. Линковщик использует стартовые файлы и библиотеки из этого каталога. Проверка отклоняет CLI или библиотеку с зависимостью от символов новее GLIBC_2.32.

Проверка совместимости запускает CLI и тест C с загрузчиком из ISO и явным путём поиска его библиотек в контейнере p10 без сети. Дополнительно тест упаковки устанавливает RPM в чистый временный контейнер p10 с его штатными библиотеками, запускает программу и удаляет пакет. Для переносимого архива можно обойтись первыми тремя командами.

При передаче `CARGO_TARGET_DIR` укажите соответствующий каталог `release` вторым аргументом `bundle.py`. Пакет собирается из проверенных бинарных файлов. Имя архива и версия в spec должны соответствовать версии в Cargo.toml. Подпись пакета автоматически не создаётся.

## Сборка настольных редакторов alpha.5

Ветка `gui/blue` содержит текстовый редактор, `gui/green` — табличный. Общий тег `v0.1.0-alpha.5` объединяет обе ветки, для сборки общего RPM нужен этот тег. Архив ядра от исходного тега `v0.1.0-alpha.4` не менялся. CLI и Cargo.toml показывают версию ядра.

В корне checkout подготовьте архив. Для скачивания показан GitHub CLI.

```sh
mkdir -p target/core
gh release download v0.1.0-alpha.4 -R dartvaiderlord-code/Rusty-office -p '*linux-x86_64.tar.gz' -D target/core
echo 'f637c22b16abb299894e668bbb415cc7665e9a465e9b67e93f5227a423bc89e0  target/core/Rusty-office-0.1.0-alpha.4-linux-x86_64.tar.gz' | sha256sum -c -
tar xzf target/core/Rusty-office-0.1.0-alpha.4-linux-x86_64.tar.gz -C target/core
```

Под Альт p10 x86-64 установите `gcc-c++ make qt5-base-devel qt5-svg-devel libzip-devel fontconfig fonts-ttf-liberation qt5-translations`. Сборка и тестирование выполняются от обычного пользователя.

```sh
export CORE_DIR="$PWD/target/core/Rusty-office-0.1.0-alpha.4-linux-x86_64"
sh desktop/build.sh
sh desktop/test.sh
```

Тесты Qt offscreen работают с временными документами. Снимки окон находятся в `target/desktop/test-blue/blue.png` и `target/desktop/test-green/green.png`. Для разработки вместо архива можно собрать ядро командой `cargo build --locked --release` и не задавать CORE_DIR.

В том же дереве с готовыми программами запустите `sh packaging/desktop-rpm.sh` в Debian 13 с пакетами `rpm` и `desktop-file-utils`. Скрипт проверяет контрольную сумму архива, имена запуска и заголовок API. Итоговый файл появится в `target/desktop-rpm/RPMS/x86_64/`. Для проверки установите пакет в тестовую систему p10 с `xorg-xvfb` и `xdotool`, затем запустите `bash packaging/check-desktop.sh` от обычного пользователя. Скрипт использует отдельный дисплей :93.
