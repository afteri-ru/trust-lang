# trust-playground — сервис песочницы TrustLang

Пакет `trust-playground-<major>` устанавливает узел-исполнитель песочницы (режим
`trust-playground` по умолчанию):

- исполняемый файл: `/usr/lib/trust-lang-<major>/bin/trust-playground`
  (точка входа `/usr/bin/trust-playground` создаётся через `update-alternatives`);
- unit systemd: `/usr/lib/systemd/system/trust-playground.service`;
- конфигурация: `/etc/trust-playground/trust-playground.conf`.

Узел сам подключается к балансировщику (исходящее HTTPS-соединение), по reverse
long-poll забирает задачи и выполняет транспиляцию Trust → C++ через `trust-lsp`
(поставляется пакетом `trust-lang-<major>`, от которого зависит этот пакет).

## Включение сервиса

Сервис **не включается при установке**: ему нужен токен узла, который выдаёт
администратор балансировщика (64 hex-символа).

1. Укажите токен в `/etc/trust-playground/trust-playground.conf`:

   ```
   worker.token=<64 hex>
   ```

   Остальные параметры (`worker.playground_url`, `worker.lsp_bin`,
   `worker.max_parallel`, `worker.project_dir` и т.д.) уже заполнены разумными
   значениями по умолчанию и задокументированы комментариями в коде.

2. Запустите сервис:

   ```sh
   sudo systemctl enable --now trust-playground
   ```

3. Логи и состояние:

   ```sh
   systemctl status trust-playground
   journalctl -u trust-playground -f
   ```

После изменения конфигурации: `sudo systemctl restart trust-playground`.

## Удаление

```sh
sudo apt remove trust-playground-<major>     # сервис останавливается и отключается
sudo apt purge trust-playground-<major>      # + конфиг и /var/lib/trust-playground
```

## Альтернатива без пакета (tarball)

В архиве `trust-lang-*.tar.gz` тот же сервис настраивает скрипт
`lib/trust-lang-<major>/share/playground/trust-playground-service.sh`
(`--dry-run` — показать план без изменений, `--uninstall` — удалить).
