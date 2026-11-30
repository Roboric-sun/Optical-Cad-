# Optical CAD 1.9.1 · Zemax Test

Сборка для ручного сравнения результатов Optical CAD с Zemax 13. Откройте последовательный файл через **Файл → Импорт Zemax ZMX…** и выберите нужное поле, длину волны и сетку зрачка в настройках анализа.

Окна анализа помечают расчёт как экспериментальный. Если прошла только часть лучей и оценка RMS недостоверна, программа показывает значение по дошедшим лучам и их количество. JSON и CSV для RMS помечают такое поле как `partial`. Если модель не определяет величину, результат остаётся недоступным. Ограничения импорта, геометрии и фазы описаны в [руководстве](docs/ZEMAX_13_RU.md).

[Тестовые установщики 1.9.1](https://github.com/Roboric-sun/Optical-Cad-/releases/tag/zemax-test-1.9.1) · [Стабильный дипломный выпуск 1.9.0](https://github.com/Roboric-sun/Optical-Cad-/releases/tag/desktop-48-1). Windows-версия устанавливается рядом со стабильной под именем Optical CAD Zemax Test.

## Сборка и проверка

Нужны CMake ≥ 3.24, компилятор C++20 и Qt ≥ 6.5 с Widgets, Concurrent и Test.

```sh
cmake --preset desktop
cmake --build --preset desktop --parallel
ctest --preset desktop
```
