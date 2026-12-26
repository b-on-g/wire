# $bog_wire_zed

Подсветка wire в Zed: грамматика tree-sitter в `grammar/` и расширение Zed рядом с ней. Подсвечивает объявления `type` и `object`, методы, действия, `if`/`else`, `solid`, параметр `next?`, типы, FQN, тексты с подстановкой `{…}` и экранированием, списки, словари, записи и привязки `<=`. Ключевые слова там, где они имена (`type: text`, `action action()`, `x.if`), разбираются как имена, `fail` и `failed` подсвечены как встроенные. Объекты, поля, методы и действия видны в outline.

## Установка

1. Нужен Rust через `rustup`: Zed собирает расширения сам. wasi-sdk для грамматики он скачает при первой установке.
2. В Zed: палитра команд, `zed: install dev extension`.
3. Выбрать папку `bog/wire/zed`, где лежит `extension.toml`.
4. Открыть любой `.wire`, язык внизу справа должен стать `Wire`.

Если не подхватилось: `zed: open log`, или запустить `zed --foreground` из терминала и смотреть вывод.

## Как Zed берёт грамматику

`extension.toml` указывает на этот git-репозиторий по `file://`, подпапку `zed/grammar` и коммит `rev`. Zed клонирует этот коммит и собирает `src/parser.c` в wasm, поэтому незакоммиченные правки грамматики он не видит.

После правки `grammar/grammar.js`:

```sh
cd bog/wire/zed/grammar
tree-sitter generate
tree-sitter test
```

Закоммитить `grammar.js` и `src/`, вписать хеш этого коммита в `rev`, затем в Zed на странице расширений нажать `Rebuild` у Wire (или поставить заново). Правки `languages/wire/*.scm` коммита не требуют, хватает `Rebuild`.

Если репозиторий лежит не в `/Users/cmyser/code/mam/bog/wire`, поправить `repository` в `extension.toml`.

## Проверка

```sh
cd bog/wire/zed/grammar
tree-sitter parse -s $( find ../.. -name '*.wire' )
tree-sitter test
```

Для `tree-sitter highlight` нужен `config.json`, где в `parser-directories` лежит папка с ссылкой `tree-sitter-wire` на `grammar/`, и запуск с `--config-path`.
