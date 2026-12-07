# diag_configs

Invalid config samples for manual diagnostics checks. The file names are the
canonical ones from `tools/langdefs.py`, so opening a file directly selects the
language automatically:

| Файл | Язык | Ожидаемые ошибки |
|---|---|---|
| `nginx/nginx.conf` | Nginx | `listen 80` без `;` перед `}`; лишняя `}`; незакрытая кавычка |
| `apache/httpd.conf` | Apache | лишний `</VirtualHost>`; незакрытый `<VirtualHost>` |
| `ssh/sshd_config` | SSH Config | `Host` и `Match` без шаблона; незакрытая кавычка |

Открыть: File → Open, выбрать файл; в статусной строке должен появиться
`N err`, красные волны и переходы F8/Shift+F8. Для nginx ожидается 3 ошибки,
для Apache — 2, для SSH — 3; ожидаемые коды проверяются в
`tests/test_brd_diag.c` (`acceptance_assets`).

Чистые образцы для сравнения лежат в `assets/lex/build/`: `nginx.conf`,
`httpd.conf`, `sshd_config`.
