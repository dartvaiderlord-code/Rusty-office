# Rusty-office

**0.1.0-alpha.5 · Rusty Office Blue и Green для Альт Рабочая станция 10.4 x86-64**

[Скачать установочный RPM](https://github.com/dartvaiderlord-code/Rusty-office/releases/download/v0.1.0-alpha.5/rusty-office-0.1.0-alt0.5.alpha.x86_64.rpm) · [Релиз, контрольные суммы и снимки окон](https://github.com/dartvaiderlord-code/Rusty-office/releases/tag/v0.1.0-alpha.5)

- **[Rusty Office Blue](https://github.com/dartvaiderlord-code/Rusty-office/blob/gui/blue/docs/blue.md)** — текстовый редактор DOCX с оформлением текста, списками, таблицами, поиском, предпросмотром и экспортом PDF. Ветка `gui/blue`.
- **[Rusty Office Green](https://github.com/dartvaiderlord-code/Rusty-office/blob/gui/green/docs/green.md)** — редактор XLSX с формулами, несколькими листами, стилями и оформлением диапазонов. Ветка `gui/green`.

Это предварительная версия. Сохраните оригиналы важных файлов. Сложные объекты и оформление могут отображаться иначе. Изменённый импортированный DOCX записывается в отдельный файл. Подробнее о ядре в [матрице совместимости](docs/compatibility.md).

## Установка на Альт Рабочая станция 10.4

Скачайте RPM и `SHA256SUMS.txt` в один каталог. В нём проверьте сумму. Пакет не подписан.

```sh
sha256sum --check --ignore-missing SHA256SUMS.txt
```

С правами администратора в каталоге загрузки выполните команды ниже. Для зависимостей Qt 5 и libzip нужны подключённые репозитории p10 или локальный источник пакетов.

```sh
apt-get update
apt-get install ./rusty-office-0.1.0-alt0.5.alpha.x86_64.rpm
```

Оба редактора появятся в меню «Офис». Команды запуска — `rusty-office-blue` и `rusty-office-green`. Пакет обновляет прежнюю версию `rusty-office`, сохраняя консольную программу, библиотеку и заголовок C. Для удаления используйте `apt-get remove rusty-office`.

## Ядро Rusty-office 0.1.0-alpha.4

Релиз рабочего стола использует неизменённое ядро alpha.4. Для редакторов выбран C++17 с Qt 5 Widgets. Интерфейс работает через C ABI, у каждого окна свой рабочий поток. Подключение к сети для редактирования не требуется. [Инструкции по сборке графических приложений и RPM](packaging/README.md).

## Отображение документов

Встроенный режим Word поддерживает PNG и PDF, подключение шрифтов, диагностику замен и показ исправлений. Внешний режим LibreOffice для доверенных DOCX и XLSX доступен по явному запросу. См. [настройки отображения и сравнение с Word](docs/rendering.md). В четвёртой альфе исправлены интервалы в начале документа, ширина ряда таблиц в старых режимах совместимости и маркеры списков. Для документов с Verdana добавлен открытый шрифт-замена Rusty Sans. Вёрстка по-прежнему может отличаться от Word.

## Сборка ядра

Нужны стабильный Rust, Cargo и системный линковщик. В Linux, включая Альт, нужен компилятор C с библиотеками разработки для вашей архитектуры. При первой сборке Cargo скачает зависимости. Графический стек не требуется.

```sh
cargo build --locked --release
cargo test --locked --all-targets
cargo run --locked --release --example native -- .
```

Последняя команда создаст в текущем каталоге `orders.xlsx` с диаграммой и `report.docx` с рассчитанным итогом. Используйте пустой каталог для примеров. Для подготовки переносимой Linux-сборки из новой системы см. [сборку для Альт](packaging/README.md). В `target/release` появятся `rusty-office`, Rust-библиотека и динамическая библиотека для вашей ОС. Заголовок C находится в [include/rusty_office.h](include/rusty_office.h).

## Быстрый старт

Из корня проекта в Linux выполните следующие команды.

```sh
mkdir -p target/demo
office=target/release/rusty-office
"$office" new-word target/demo/meeting.docx examples/word.json
"$office" info target/demo/meeting.docx
echo '{"format":"pdf"}' | "$office" export target/demo/meeting.docx - > target/demo/meeting.pdf

book=target/demo/sales.xlsx
"$office" new-excel "$book" Заказы
"$office" edit "$book" "$book" examples/excel.json
"$office" edit "$book" "$book" examples/layout.json
echo '{"op":"range","sheet":"Заказы","at":"D4","rows":1,"columns":1}' | "$office" query "$book" -
```

В ячейке D4 будет формула `=SUM(D2:D3)` и результат 6360. Аргумент `-` читает JSON из стандартного ввода. Обычная строка в Excel всегда остаётся текстом, включая строки со знаком `=` в начале. Формулы передаются отдельным объектом. Для вывода PDF и других двоичных данных используйте новый путь. Перенаправление оболочки `>` обрезает существующий файл до запуска программы.

## Восстановление

```sh
"$office" versions "$book"
"$office" recover "$book" target/demo/recovered.xlsx
"$office" recover "$book" target/demo/previous.xlsx "$version_id"
```

В последней команде подставьте в `version_id` поле `id` из списка. Путь исходного файла нужен для поиска копий даже после удаления. Без ID программа перебирает версии от новой к старой до первой с верной контрольной суммой, которую удаётся открыть. Это может быть несохранённый черновик. Для выбора конкретного сохранения используйте ID.

По умолчанию каталог `.rusty-office` лежит рядом с файлом. Для каждого имени есть отдельный подкаталог. Хранятся до 10 черновиков, 10 копий до перезаписи и 2 последних снимка сохраняемых данных. Восстановление в другой файл оставляет оригинал без изменений. Если указать существующий путь, его содержимое также попадёт в резервную копию.

Для независимой копии укажите отдельный каталог для этой книги на другом носителе. Пример предполагает, что второй диск уже подключён к `/mnt/backup`.

```sh
"$office" backup "$book" /mnt/backup/orders
"$office" backup-versions /mnt/backup/orders
"$office" recover-backup /mnt/backup/orders target/demo/rescued.xlsx
```

Команда `backup` создаёт один снимок. Повторяйте её после важных изменений. Для восстановления из этого каталога исходная папка не нужна.

**Копии содержат документ целиком, без шифрования.** Ограничьте доступ к каталогу, особенно на общих дисках. Удаление файла не удаляет копии. При потере каталога или диска вместе с копиями этот механизм не поможет. Для несохранённых документов и изолированного хранилища приложения предусмотрен `Session::set_recovery`. См. [правила сохранения и восстановления](docs/recovery.md).

## Подключение к приложению

```rust
use rusty_office::{Result, Session};

fn main() -> Result<()> {
    let mut doc = Session::new_word()?;
    doc.edit_word(|d| {
        d.add_paragraph("Счёт").style("Heading1");
        d.add_paragraph("К оплате ").add_run("6 360 ₽").bold(true);
        Ok(())
    })?;
    doc.save("invoice.docx")?;
    Ok(())
}
```

- [Описание интерфейса и протокола](docs/api.md) охватывает чтение, изменение, экспорт, обработку ошибок и C ABI.
- [Пример на Rust](examples/native.rs) связывает расчёт в книге с текстовым отчётом.
- [Пример на C](tests/c_api.c) открывает файл из памяти и получает его данные без промежуточного файла.
- [Проверка форматов и производительности](docs/compatibility.md) описывает независимые тесты и ограничения.

Ядро использует [rdocx](https://github.com/tensorbee/rdocx) для Word, [Formualizer](https://github.com/psu3d0/formualizer) для вычислений и [rust_xlsxwriter](https://github.com/jmcnamara/rust_xlsxwriter) для создания книг. Версии зафиксированы в `Cargo.lock`. Перед распространением двоичных сборок проверьте лицензии зависимостей и встроенных шрифтов.
