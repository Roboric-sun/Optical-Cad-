# Optical CAD — дипломная работа

Дипломная версия **1.9.0**. Система позволяет задать оптическую схему, проследить ход лучей и оценить качество изображения. Расчётное ядро реализовано на C++20, графический интерфейс — на Qt 6.

Импорт из Zemax: **Файл → Импорт Zemax ZMX…**. Поддерживаемые схемы, ограничения и Python API: [импорт Zemax 13](docs/ZEMAX_13_RU.md).

[![Скачать для Windows](https://img.shields.io/badge/Скачать-Windows_x64-0078D4?style=for-the-badge)](https://github.com/Roboric-sun/Optical-Cad-/releases/download/desktop-48-1/OpticalCAD-Setup-Windows-x64.exe)
[![Скачать для macOS](https://img.shields.io/badge/Скачать-macOS_Apple_Silicon-333333?style=for-the-badge)](https://github.com/Roboric-sun/Optical-Cad-/releases/download/desktop-48-1/OpticalCAD-macOS-arm64.zip)

## Скачать и установить

**Windows 10/11 x64:** нажмите кнопку выше, запустите установщик и откройте Optical CAD через меню «Пуск». Qt и библиотеки выполнения входят в пакет; компилятор и Qt SDK не нужны. Установка не требует прав администратора.

**macOS Apple Silicon:** скачайте архив кнопкой выше, распакуйте и откройте `optical_cad.app`. Пакеты пока без сертификата издателя и нотариализации Apple, поэтому система может показать предупреждение безопасности. Для встроенной Python-консоли отдельно нужен Python 3.

## Материалы для защиты

| Материал | Ссылка |
|---|---|
| Исходный код версии 1.9.0 | [Снимок исходников](https://github.com/Roboric-sun/Optical-Cad-/tree/03c30b2a3593c8683fdc63c4caeb2e227fdfb5bf) |
| Установщики и контрольные суммы | [Выпуск 1.9.0](https://github.com/Roboric-sun/Optical-Cad-/releases/tag/desktop-48-1) |
| Схемы для демонстрации | [Примеры](examples/) |
| Методика проверки | [Тестирование](docs/TESTING.md) |
| Возможности и ограничения расчётов | [История изменений](docs/CHANGELOG.md) |

## Демонстрация расчёта

1. Откройте [пример одиночной линзы](examples/singlet.optcad).
2. Посмотрите ход лучей и откройте «Точечную диаграмму». Измените расстояние от последней поверхности до изображения и сравните размер пятна.
3. Запустите «Автофокус» и повторите анализ. В версии 1.9 также можно исследовать [афокальную систему](examples/afocal_telescope.optcad) и [сопряжения и допуски](examples/conjugates_tolerances.optcad).

## Сборка

Для настольного приложения нужны CMake 3.24 или новее, компилятор C++20 и Qt 6.5 или новее с Widgets, Concurrent и Test. При необходимости укажите путь к комплекту Qt через `-DCMAKE_PREFIX_PATH` на первом шаге.

```sh
cmake --preset desktop
cmake --build --preset desktop --parallel
ctest --preset desktop
```

Для сборки и проверки расчётного ядра без Qt используйте пресет `core` во всех трёх командах.

## Устройство проекта

| Каталог | Назначение |
|---|---|
| [include/optics](include/optics/) и [src/core](src/core/) | Модель оптической системы, трассировка и численные расчёты |
| [src/app](src/app/) | Редакторы Qt, окна анализа, чтение и запись проектов |
| [scripts](scripts/) | Сценарии сборки, Python API и независимые проверки |
| [tests](tests/) | Автоматические тесты ядра, интерфейса и файловых форматов |
| [docs](docs/) | Методики расчёта, результаты проверок и ограничения |

[Руководство по интерфейсу](docs/UI_REFERENCE.md) · [Python API](docs/PYTHON_API_RU.md) · [Сравнение с Geopter](docs/GEOPTER_PARITY.md) · [Источники оптических данных](docs/SOURCES.md)
