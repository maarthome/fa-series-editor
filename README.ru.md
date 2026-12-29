> **Note / Примечание:** this fork targets the Roland FANTOM-06/07/08, not
> the FA-06/07/08. The text below is the upstream FA documentation and has
> not been retranslated — see [README.md](README.md) for this fork.
> Этот форк предназначен для Roland FANTOM-06/07/08, а не для FA-06/07/08.
> Актуальная документация — в [README.md](README.md).

# FA Series Editor

> **Ранняя beta — v0.3.0-beta.1**

Неофициальный открытый VST3/Standalone-редактор и MIDI-мост для Roland FA-06,
FA-07 и FA-08 под Windows x64.

## Быстрый старт в Ableton Live

1. Добавьте отдельный `FA Editor` на каждую MIDI-дорожку.
2. На первой дорожке выполните `Connect → Identify → Pull from FA`.
3. В каждом экземпляре выберите нужную кнопку `PART 01…16`.
4. MIDI-канал клипа можно оставить любым: плагин сам направит Channel Voice
   сообщения на проверенный Receive Channel выбранного Part.
5. Верните звук синтезатора отдельной Audio Track через USB Audio или
   аудиоинтерфейс.

До Pull применяется запасная схема `Part N → MIDI Channel N`. Если два Parts
слушают один канал, они могут звучать одновременно. Если Part Switch выключен,
редактор покажет предупреждение, но не включит его автоматически.

## Безопасность записи

- `Connect` и загрузка проекта ничего не записывают в синтезатор.
- `Push to FA` доступен только после Identity и валидного Pull, требует
  подтверждения и проверяет результат обратным чтением.
- `Live Write` по умолчанию выключен и снова выключается при загрузке проекта.
- Изменяется только Temporary Studio Set; User Memory не записывается.

## Каталог тембров

Публичная сборка не содержит фирменные названия Roland. В ней используются
числовые элементы вроде `SN-A 001` и `SN-S 0001`; выбор тембра и стрелки
продолжают работать.

Свои локальные подписи можно добавить в:

```text
%LOCALAPPDATA%\FA Series Editor\tones.csv
```

Формат:

```csv
msb,lsb,program,name,category
```

`program` — нулевое MIDI-значение 0–127. CSV меняет только отображаемое имя и
категорию существующего MSB/LSB/Program и не может изменить MIDI-маршрутизацию.

## Установка

Скачайте beta и `SHA256SUMS.txt` со страницы
[v0.3.0-beta.1](https://github.com/vvintt/fa-series-editor/releases/tag/v0.3.0-beta.1).
Распакуйте целиком папку `FA Editor.vst3` в:

```text
%LOCALAPPDATA%\Programs\Common\VST3
```

Сборка не подписана цифровой подписью, поэтому Windows SmartScreen может
показать предупреждение о неизвестном издателе. Сверяйте SHA-256 и скачивайте
только из Releases этого репозитория.

Полная техническая документация находится в [README.md](README.md).

Проект распространяется по `AGPL-3.0-only` и не связан официально с Roland или
Ableton.
