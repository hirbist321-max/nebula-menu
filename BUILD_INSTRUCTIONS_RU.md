# Как получить готовый Windows `.geode`

Этот архив содержит исходники NEBULA и workflow автоматической сборки. Готового `.geode` внутри архива нет. Windows toolchain запускается на стороне GitHub Actions, поэтому Visual Studio Build Tools и Windows SDK на локальном ПК для этого пути не нужны.

## 1. Создай репозиторий

Открой <https://github.com/new>, создай пустой репозиторий (например, `nebula-menu`). Не добавляй автоматически README, License или `.gitignore`, так как они уже есть в проекте.

## 2. Загрузи исходники

Распакуй архив. Открой PowerShell именно в папке, где лежат `mod.json`, `CMakeLists.txt` и папка `.github`. Выполни, заменив URL на адрес своего репозитория:

```powershell
git init
git add .
git commit -m "NEBULA v0.6.0"
git branch -M main
git remote add origin https://github.com/YOUR_NAME/nebula-menu.git
git push -u origin main
```

## 3. Получи artifact

1. Открой свой репозиторий на GitHub.
2. Перейди во вкладку **Actions**.
3. Открой workflow **Build NEBULA for Windows**.
4. Дождись завершения job.
5. Если job зелёный, скачай artifact `NEBULA-Windows-Geode` внизу страницы запуска.
6. Распакуй artifact. Внутри должен находиться файл `.geode`.
7. В Geometry Dash открой Geode → Mods → Install from file и укажи этот `.geode`.

Workflow также можно запустить вручную через **Actions → Build NEBULA for Windows → Run workflow**.

## Если сборка красная

Открой job `build` и найди первую строку компилятора, начинающуюся с `error:`. Пришли эту строку и 20–30 строк вокруг неё. Не меняй наугад версии SDK, GD или CMake — сначала нужно увидеть конкретную причину.

## Важно

- Workflow собирает для Windows x64, Geometry Dash 2.2091 и Geode 6.1.0.
- Наличие workflow не означает, что сборка уже прошла. В этой среде `.geode` не компилировался и runtime-тест не выполнялся.
- Если GitHub Actions успешно завершится, это подтвердит компиляцию, но всё равно нужно проверить мод в игре.
- TPS Bypass в этой версии экспериментальный; автономного бота-проходчика и predictive Click Between Frames нет. Подробности см. в `FEATURE_MATRIX_RU.md` и `README_RU.md`.
