<?xml version='1.0' encoding='utf-8'?>
<TS version="2.1" language="ru">
  <context>
    <name>MainWindow</name>
    <message>
      <source>Agent Redactor</source>
      <translation>Agent Redactor</translation>
    </message>
    <message>
      <source>Update ready to install</source>
      <translation>Обновление готово к установке</translation>
    </message>
    <message>
      <source>Agent Redactor %1 has been downloaded. Restart now to apply the update.</source>
      <translation>Agent Redactor %1 скачан. Перезапустите сейчас, чтобы применить обновление.</translation>
    </message>
    <message>
      <source>Restart now</source>
      <translation>Перезапустить сейчас</translation>
    </message>
    <message>
      <source>Later</source>
      <translation>Позже</translation>
    </message>
    <message>
      <source>Check for updates</source>
      <translation>Проверить обновления</translation>
    </message>
    <message>
      <source>You're up to date.</source>
      <translation>У вас последняя версия.</translation>
    </message>
    <message>
      <source>Couldn't check for updates. Try again later.</source>
      <translation>Не удалось проверить обновления. Повторите попытку позже.</translation>
    </message>
    <message>
      <source>On</source>
      <translation>На</translation>
    </message>
    <message>
      <source>Off</source>
      <translation>Выключенный</translation>
    </message>
    <message>
      <source>How to use Agent Redactor</source>
      <translation>Как использовать Agent Redactor</translation>
    </message>
    <message>
      <source>API Proxy</source>
      <translation>API-прокси</translation>
    </message>
    <message>
      <source>AI Powered Detection Model</source>
      <translation>Модель обнаружения на основе ИИ</translation>
    </message>
    <message>
      <source>Regex Patterns</source>
      <translation>Шаблоны регулярных выражений</translation>
    </message>
    <message>
      <source>Keywords</source>
      <translation>Ключевые слова</translation>
    </message>
    <message>
      <source>Password</source>
      <translation>Пароль</translation>
    </message>
    <message>
      <source>Statistics</source>
      <translation>Статистика</translation>
    </message>
    <message>
      <source>Session Redactions</source>
      <translation>Редактирования сеанса</translation>
    </message>
    <message>
      <source>Logs</source>
      <translation>Журналы</translation>
    </message>
    <message>
      <source>Language</source>
      <translation>Язык</translation>
    </message>
    <message>
      <source>Updates</source>
      <translation>Обновления</translation>
    </message>
    <message>
      <source>Prompt</source>
      <translation>Промпт</translation>
    </message>
    <message>
      <source>Name:</source>
      <translation>Имя:</translation>
    </message>
    <message>
      <source>Local URL</source>
      <translation>Локальный URL</translation>
    </message>
    <message>
      <source>Forward To</source>
      <translation>Пересылать на</translation>
    </message>
    <message>
      <source>API Key</source>
      <translation>Ключ API</translation>
    </message>
    <message>
      <source>Confidence threshold:</source>
      <translation>Порог уверенности:</translation>
    </message>
    <message>
      <source>Profiles</source>
      <translation>Профили</translation>
    </message>
    <message>
      <source>1. Configure your profile below (or use the default)</source>
      <translation>1. Настройте свой профиль ниже (или используйте профиль по умолчанию)</translation>
    </message>
    <message>
      <source>2. Point your LLM client (Claude Code, OpenClaw, etc.) at the Local URL shown below</source>
      <translation>2. Направьте свой LLM-клиент (Claude Code, OpenClaw и т. д.) на локальный URL, указанный ниже</translation>
    </message>
    <message>
      <source>3. We sit between your client and real API. Everything stays on your machine. Sensitive data is redacted locally before any request leaves your computer ensuring your data never touches our server</source>
      <translation>3. Мы находимся между вашим клиентом и реальным API. Все остается на вашем компьютере. Конфиденциальные данные редактируются локально, прежде чем какой-либо запрос покинет ваш компьютер, гарантируя, что ваши данные никогда не попадут на наш сервер</translation>
    </message>
    <message>
      <source>The address your LLM client points at</source>
      <translation>Адрес, на который указывает ваш LLM-клиент</translation>
    </message>
    <message>
      <source>The real API endpoint that receives your redacted requests</source>
      <translation>Реальная конечная точка API, которая получает ваши отредактированные запросы</translation>
    </message>
    <message>
      <source>AI-powered detection runs locally as an additional layer of defense. May miss data or over-redact. Use Regex Patterns and Keywords below for deterministic redaction.</source>
      <translation>Обнаружение на основе ИИ работает локально как дополнительный уровень защиты. Может пропустить данные или отредактировать лишнее. Используйте шаблоны регулярных выражений и ключевые слова ниже для детерминированного редактирования.</translation>
    </message>
    <message>
      <source>Expect slightly slower responses when enabled. The model scans every message locally.</source>
      <translation>Ожидайте небольшого замедления ответов при включении. Модель сканирует каждое сообщение локально.</translation>
    </message>
    <message>
      <source>Text matching these patterns will be redacted before sending to the API</source>
      <translation>Текст, соответствующий этим шаблонам, будет отредактирован перед отправкой в API</translation>
    </message>
    <message>
      <source>Messages containing these words will be flagged for redaction</source>
      <translation>Сообщения, содержащие эти слова, будут помечены для редактирования</translation>
    </message>
    <message>
      <source>Actual redactions detected in the current session.</source>
      <translation>Фактические редактирования, обнаруженные в текущем сеансе.</translation>
    </message>
    <message>
      <source>No redactions in current session.</source>
      <translation>В текущем сеансе редактирований нет.</translation>
    </message>
    <message>
      <source>Logs are stored on this PC. Redacted logs may still contain sensitive data that detection missed.</source>
      <translation>Журналы хранятся на этом компьютере. Отредактированные журналы могут по-прежнему содержать конфиденциальные данные, которые не были обнаружены.</translation>
    </message>
    <message>
      <source>e.g., Work OpenAI</source>
      <translation>например, Работа OpenAI</translation>
    </message>
    <message>
      <source>e.g. https://openrouter.ai/api/v1</source>
      <translation>например https://openrouter.ai/api/v1</translation>
    </message>
    <message>
      <source>e.g. sk-[a-zA-Z0-9]{20,}</source>
      <translation>например sk-[a-zA-Z0-9]{20,}</translation>
    </message>
    <message>
      <source>e.g. password</source>
      <translation>например пароль</translation>
    </message>
    <message>
      <source>Add</source>
      <translation>Добавить</translation>
    </message>
    <message>
      <source>Remove</source>
      <translation>Удалить</translation>
    </message>
    <message>
      <source>Settings</source>
      <translation>Настройки</translation>
    </message>
    <message>
      <source>Report a problem</source>
      <translation>Сообщить о проблеме</translation>
    </message>
    <message>
      <source>Back</source>
      <translation>Назад</translation>
    </message>
    <message>
      <source>Include privacy notice prompt in requests</source>
      <translation>Включать промпт с уведомлением о конфиденциальности в запросы</translation>
    </message>
    <message>
      <source>Sent as a system instruction so the AI understands placeholders and uses them correctly. The default prompt is in English.</source>
      <translation>Отправляется как системная инструкция, чтобы ИИ понимал заполнители и использовал их правильно. Промпт по умолчанию — на английском языке.</translation>
    </message>
    <message>
      <source>Save prompt</source>
      <translation>Сохранить промпт</translation>
    </message>
    <message>
      <source>Reset to default</source>
      <translation>Сбросить по умолчанию</translation>
    </message>
    <message>
      <source>Show API key</source>
      <translation>Показать ключ API</translation>
    </message>
    <message>
      <source>Copy</source>
      <translation>Копировать</translation>
    </message>
    <message>
      <source>Save</source>
      <translation>Сохранять</translation>
    </message>
    <message>
      <source>Use AI model for PII detection</source>
      <translation>Использовать модель искусственного интеллекта для обнаружения личных данных</translation>
    </message>
    <message>
      <source>Case sensitive</source>
      <translation>Учитывать регистр</translation>
    </message>
    <message>
      <source>Require master password</source>
      <translation>Требовать мастер-пароль</translation>
    </message>
    <message>
      <source>Clear statistics</source>
      <translation>Очистить статистику</translation>
    </message>
    <message>
      <source>Clear</source>
      <translation>Очистить</translation>
    </message>
    <message>
      <source>Enable logging</source>
      <translation>Включить ведение журнала</translation>
    </message>
    <message>
      <source>Show sensitive information in logs</source>
      <translation>Показывать конфиденциальную информацию в журналах</translation>
    </message>
    <message>
      <source>Open log file</source>
      <translation>Открыть файл журнала</translation>
    </message>
    <message>
      <source>Open folder</source>
      <translation>Открыть папку</translation>
    </message>
    <message>
      <source>Delete all logs</source>
      <translation>Удалить все журналы</translation>
    </message>
    <message>
      <source>Start on Boot</source>
      <translation>Начать при загрузке</translation>
    </message>
    <message>
      <source>System default</source>
      <translation>Системный по умолчанию</translation>
    </message>
    <message>
      <source>Version %1</source>
      <translation>Версия %1</translation>
    </message>
    <message>
      <source>Updates are managed by the Microsoft Store.</source>
      <translation>Обновлениями управляет Microsoft Store.</translation>
    </message>
    <message>
      <source>Master Password</source>
      <translation>Мастер-пароль</translation>
    </message>
    <message>
      <source>Unlock</source>
      <translation>Разблокировать</translation>
    </message>
    <message>
      <source>Agent Redactor is locked</source>
      <translation>Редактор агента заблокирован</translation>
    </message>
    <message>
      <source>Profile name</source>
      <translation>Имя профиля</translation>
    </message>
    <message>
      <source>Proxy port</source>
      <translation>Прокси-порт</translation>
    </message>
    <message>
      <source>Forward To URL</source>
      <translation>Переслать на URL</translation>
    </message>
    <message>
      <source>API key</source>
      <translation>API-ключ</translation>
    </message>
    <message>
      <source>Confidence threshold</source>
      <translation>Порог уверенности</translation>
    </message>
    <message>
      <source>New regex pattern</source>
      <translation>Новый шаблон регулярного выражения</translation>
    </message>
    <message>
      <source>New keyword</source>
      <translation>Новое ключевое слово</translation>
    </message>
    <message>
      <source>Session redactions</source>
      <translation>Редактирование сеанса</translation>
    </message>
    <message>
      <source>Master password</source>
      <translation>Мастер-пароль</translation>
    </message>
    <message>
      <source>Enabled</source>
      <translation>Включено</translation>
    </message>
    <message>
      <source>Regex Pattern</source>
      <translation>Шаблон регулярного выражения</translation>
    </message>
    <message>
      <source>Case</source>
      <translation>Регистр</translation>
    </message>
    <message>
      <source>Keyword</source>
      <translation>Ключевое слово</translation>
    </message>
    <message>
      <source>Account number</source>
      <translation>Номер счета</translation>
    </message>
    <message>
      <source>Address</source>
      <translation>Адрес</translation>
    </message>
    <message>
      <source>Date</source>
      <translation>Дата</translation>
    </message>
    <message>
      <source>Email</source>
      <translation>Электронная почта</translation>
    </message>
    <message>
      <source>Person</source>
      <translation>Человек</translation>
    </message>
    <message>
      <source>Phone</source>
      <translation>Телефон</translation>
    </message>
    <message>
      <source>URL</source>
      <translation>URL</translation>
    </message>
    <message>
      <source>Secret</source>
      <translation>Секрет</translation>
    </message>
    <message>
      <source>Engine is not running — retrying…</source>
      <translation>Двигатель не работает — повторная попытка…</translation>
    </message>
    <message>
      <source>Default</source>
      <translation>По умолчанию</translation>
    </message>
    <message>
      <source>Enable pattern</source>
      <translation>Включить шаблон</translation>
    </message>
    <message>
      <source>Regex pattern</source>
      <translation>Шаблон регулярного выражения</translation>
    </message>
    <message>
      <source>Delete</source>
      <translation>Удалить</translation>
    </message>
    <message>
      <source>Validation Error</source>
      <translation>Ошибка проверки</translation>
    </message>
    <message>
      <source>Invalid regex syntax.</source>
      <translation>Неверный синтаксис регулярного выражения.</translation>
    </message>
    <message>
      <source>Enable keyword</source>
      <translation>Включить ключевое слово</translation>
    </message>
    <message>
      <source>Yes</source>
      <translation>Да</translation>
    </message>
    <message>
      <source>No</source>
      <translation>Нет</translation>
    </message>
    <message>
      <source>Keyword text</source>
      <translation>Текст ключевого слова</translation>
    </message>
    <message>
      <source>Port must be between 1024 and 65535.</source>
      <translation>Порт должен быть в диапазоне от 1024 до 65535.</translation>
    </message>
    <message>
      <source>Port %1 is already used by profile '%2'.</source>
      <translation>Порт %1 уже используется профилем '%2'.</translation>
    </message>
    <message>
      <source>Forward To URL must start with http:// or https://.</source>
      <translation>URL для пересылки должен начинаться с http:// или https://.</translation>
    </message>
    <message>
      <source>Confidence threshold must be between 0.0 and 1.0.</source>
      <translation>Порог уверенности должен быть в диапазоне от 0,0 до 1,0.</translation>
    </message>
    <message>
      <source>Security Warning</source>
      <translation>Предупреждение безопасности</translation>
    </message>
    <message>
      <source>You are using an HTTP (unencrypted) upstream URL. Your API key will be sent in plaintext over the network.</source>
      <translation>Вы используете HTTP-URL вышестоящего сервера (не зашифрованный). Ваш ключ API будет отправлен в виде открытого текста по сети.</translation>
    </message>
    <message>
      <source>Error</source>
      <translation>Ошибка</translation>
    </message>
    <message>
      <source>The profile could not be saved because the Agent Redactor engine is not responding. Close and reopen Agent Redactor, then try again.</source>
      <translation>Не удалось сохранить профиль, так как движок Agent Redactor не отвечает. Закройте и снова откройте Agent Redactor, затем повторите попытку.</translation>
    </message>
    <message>
      <source>Profile %1</source>
      <translation>Профиль %1</translation>
    </message>
    <message>
      <source>The engine rejected the new profile.</source>
      <translation>Двигатель отверг новый профиль.</translation>
    </message>
    <message>
      <source>Remove Profile</source>
      <translation>Удалить профиль</translation>
    </message>
    <message>
      <source>Are you sure? This operation is permanent.</source>
      <translation>Вы уверены? Эта операция необратима.</translation>
    </message>
    <message>
      <source>Could not save the prompt. The engine did not accept the update.</source>
      <translation>Не удалось сохранить промпт. Движок не принял обновление.</translation>
    </message>
    <message>
      <source>Prompt text cannot be empty. Use Reset to default to restore the default prompt.</source>
      <translation>Текст промпта не может быть пустым. Используйте «Сбросить по умолчанию», чтобы восстановить исходный промпт.</translation>
    </message>
    <message>
      <source>Reset prompt to default?</source>
      <translation>Сбросить промпт к значению по умолчанию?</translation>
    </message>
    <message>
      <source>Replace your custom prompt with the default prompt?</source>
      <translation>Заменить ваш пользовательский промпт на промпт по умолчанию?</translation>
    </message>
    <message>
      <source>Proxy URL copied to clipboard</source>
      <translation>URL-адрес прокси-сервера скопирован в буфер обмена.</translation>
    </message>
    <message>
      <source>Port %1 is available</source>
      <translation>Порт %1 доступен</translation>
    </message>
    <message>
      <source>Port %1 is already in use</source>
      <translation>Порт %1 уже используется</translation>
    </message>
    <message>
      <source>This entry already exists.</source>
      <translation>Такая запись уже существует.</translation>
    </message>
    <message>
      <source>Wrong password.</source>
      <translation>Неправильный пароль.</translation>
    </message>
    <message>
      <source>Show sensitive information</source>
      <translation>Показать конфиденциальную информацию</translation>
    </message>
    <message>
      <source>Sensitive logging writes raw, unredacted values (including API keys) to the log. Only enable it while debugging.</source>
      <translation>При конфиденциальном журналировании в журнал записываются необработанные, неотредактированные значения (включая ключи API). Включайте его только во время отладки.</translation>
    </message>
    <message>
      <source>Enable logging first.</source>
      <translation>Сначала включите ведение журнала.</translation>
    </message>
    <message>
      <source>Delete all logs?</source>
      <translation>Удалить все журналы?</translation>
    </message>
    <message>
      <source>This will permanently delete the current log file and all archived session logs. This cannot be undone.</source>
      <translation>Будут безвозвратно удалены текущий файл журнала и все архивированные журналы сеансов. Это нельзя отменить.</translation>
    </message>
    <message>
      <source>Requests: %1   PII: %2   Regex: %3   Keywords: %4</source>
      <translation>Запросы: %1 Персональные данные: %2 Регулярное выражение: %3 Ключевые слова: %4</translation>
    </message>
    <message>
      <source>Downloading AI model</source>
      <translation>Скачивание модели ИИ</translation>
    </message>
    <message>
      <source>Retry</source>
      <translation>Повторить</translation>
    </message>
    <message>
      <source>The PII detection model is downloading (%1%).</source>
      <translation>Модель обнаружения личных данных загружается (%1%).</translation>
    </message>
    <message>
      <source>The model download failed. Check your internet connection, then retry. PII detection is unavailable until the download completes.</source>
      <translation>Не удалось скачать модель. Проверьте подключение к Интернету и повторите попытку. Обнаружение PII будет недоступно до завершения скачивания.</translation>
    </message>
    <message>
      <source>Are you sure you want to quit?</source>
      <translation>Вы уверены, что хотите выйти?</translation>
    </message>
    <message>
      <source>If you quit, Agent Redactor will no longer monitor and redact API traffic.</source>
      <translation>Если вы выйдете, Agent Redactor перестанет контролировать и редактировать API-трафик.</translation>
    </message>
    <message>
      <source>Quit Agent Redactor? The engine keeps running in the background.</source>
      <translation>Выйти из Agent Redactor? Двигатель продолжает работать в фоновом режиме.</translation>
    </message>
  </context>
  <context>
    <name>TrayIcon</name>
    <message>
      <source>Agent Redactor</source>
      <translation>Agent Redactor</translation>
    </message>
    <message>
      <source>Open Agent Redactor</source>
      <translation>Открыть Agent Redactor</translation>
    </message>
    <message>
      <source>Start on Boot</source>
      <translation>Начать при загрузке</translation>
    </message>
    <message>
      <source>Language</source>
      <translation>Язык</translation>
    </message>
    <message>
      <source>Quit</source>
      <translation>Выйти</translation>
    </message>
  </context>
  <context>
    <name>PasswordEnableDialog</name>
    <message>
      <source>Enable password protection</source>
      <translation>Включить защиту паролем</translation>
    </message>
    <message>
      <source>Choose a master password for Agent Redactor. It protects your stored API keys on this machine and is unrelated to your login password.</source>
      <translation>Выберите главный пароль для Agent Redactor. Он защищает ваши сохраненные ключи API на этом компьютере и не связан с вашим паролем для входа.</translation>
    </message>
    <message>
      <source>New password:</source>
      <translation>Новый пароль:</translation>
    </message>
    <message>
      <source>Confirm password:</source>
      <translation>Подтвердите пароль:</translation>
    </message>
    <message>
      <source>Password must not be empty.</source>
      <translation>Пароль не должен быть пустым.</translation>
    </message>
    <message>
      <source>Passwords do not match.</source>
      <translation>Пароли не совпадают.</translation>
    </message>
  </context>
  <context>
    <name>PasswordUnlockDialog</name>
    <message>
      <source>Unlock Agent Redactor</source>
      <translation>Разблокировать Редактор Агента</translation>
    </message>
    <message>
      <source>Enter your master password to unlock.</source>
      <translation>Введите свой мастер-пароль для разблокировки.</translation>
    </message>
  </context>
  <context>
    <name>SupportReportDialog</name>
    <message>
      <source>Report a problem</source>
      <translation>Сообщить о проблеме</translation>
    </message>
    <message>
      <source>Send a report to Negative Star Innovators. Nothing is sent until you review the information below and select Send report.</source>
      <translation>Отправьте отчёт в Negative Star Innovators. Ничего не будет отправлено, пока вы не проверите приведённые ниже сведения и не выберете Отправить отчёт.</translation>
    </message>
    <message>
      <source>Privacy policy</source>
      <translation>Политика конфиденциальности</translation>
    </message>
    <message>
      <source>Information that will be sent</source>
      <translation>Информация, которая будет отправлена</translation>
    </message>
    <message>
      <source>App: %1 (engine %2)
OS: %3 %4 | Arch: %5
Channel: %6 | Package: %7</source>
      <translation>Приложение: %1 (движок %2)
ОС: %3 %4 | Архитектура: %5
Канал: %6 | Пакет: %7</translation>
    </message>
    <message>
      <source>Email address (optional, only for replies about this report)</source>
      <translation>Адрес эл. почты (необязательно, только для ответов по этому отчёту)</translation>
    </message>
    <message>
      <source>Describe the problem, what you expected, and steps to reproduce it.</source>
      <translation>Опишите проблему, ожидаемое поведение и шаги для её воспроизведения.</translation>
    </message>
    <message>
      <source>What went wrong? (required)</source>
      <translation>Что пошло не так? (обязательно)</translation>
    </message>
    <message>
      <source>Include logs</source>
      <translation>Включить журналы</translation>
    </message>
    <message>
      <source>Review the logs below. If anything looks sensitive, deselect Include logs.</source>
      <translation>Проверьте журналы ниже. Если что-то выглядит конфиденциальным, снимите флажок Включить журналы.</translation>
    </message>
    <message>
      <source>Send report</source>
      <translation>Отправить отчёт</translation>
    </message>
    <message>
      <source>Cancel</source>
      <translation>Отмена</translation>
    </message>
    <message>
      <source>Sending your report…</source>
      <translation>Отправка отчёта…</translation>
    </message>
    <message>
      <source>Copy reference</source>
      <translation>Копировать номер</translation>
    </message>
    <message>
      <source>Done</source>
      <translation>Готово</translation>
    </message>
    <message>
      <source>No standard logs recorded. Turn on Enable logging and reproduce the issue to include traffic logs, or send your description without logs.</source>
      <translation>Стандартные журналы не записаны. Включите параметр Включить ведение журнала и воспроизведите проблему, чтобы приложить журналы трафика, или отправьте описание без журналов.</translation>
    </message>
    <message>
      <source>%1 log entries shown below.</source>
      <translation>Ниже показано записей журнала: %1.</translation>
    </message>
    <message>
      <source>Enter a valid email address or leave it empty.</source>
      <translation>Введите действительный адрес эл. почты или оставьте поле пустым.</translation>
    </message>
    <message>
      <source>Enter a description before sending your report.</source>
      <translation>Введите описание перед отправкой отчёта.</translation>
    </message>
    <message>
      <source>Reference: %1</source>
      <translation>Номер обращения: %1</translation>
    </message>
    <message>
      <source>Report submitted successfully. For follow-up, email support@negativestarinnovators.com and include your reference number.</source>
      <translation>Отчёт успешно отправлен. Для дальнейшей связи напишите на support@negativestarinnovators.com и укажите номер обращения.</translation>
    </message>
    <message>
      <source>Report submitted successfully. We may reply to you at %1.</source>
      <translation>Отчёт успешно отправлен. Мы можем ответить вам по адресу %1.</translation>
    </message>
    <message>
      <source>The support service returned an unexpected response.</source>
      <translation>Служба поддержки вернула неожиданный ответ.</translation>
    </message>
    <message>
      <source>Report not sent: %1</source>
      <translation>Отчёт не отправлен: %1</translation>
    </message>
  </context>
</TS>