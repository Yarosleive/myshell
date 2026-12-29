# Форматирование и статический анализ

В проекте настроены `.clang-format` и `.clang-tidy`.

## `clang-format`

Проверить, что весь код соответствует `.clang-format` (без изменения файлов):

```sh
clang-format --dry-run --Werror src/*.c src/arithmetic/*.c inc/*.h
```

Если `clang-format` не в `PATH`, можно использовать встроенный из Xcode Command Line Tools:

```sh
/Library/Developer/CommandLineTools/usr/bin/clang-format --dry-run --Werror src/*.c src/arithmetic/*.c inc/*.h
```

Автоматически отформатировать все файлы:

```sh
clang-format -i src/*.c src/arithmetic/*.c inc/*.h
```

## `clang-tidy`

Запустить статический анализ по конфигурации `.clang-tidy`:

```sh
/opt/homebrew/opt/llvm/bin/clang-tidy --quiet src/*.c src/arithmetic/*.c -- -std=c23 -Iinc -D_POSIX_C_SOURCE=200809L
```

Если `/opt/homebrew/opt/llvm/bin` добавлен в `PATH`, достаточно:

```sh
clang-tidy --quiet src/*.c src/arithmetic/*.c -- -std=c23 -Iinc -D_POSIX_C_SOURCE=200809L
```
