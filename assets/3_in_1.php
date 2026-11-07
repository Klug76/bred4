<?php
/**
 * Демонстрационный файл для проверки подсветки синтаксиса
 * Смешанный PHP + HTML + JS + CSS
 *
 * @package DemoPackage
 * @author  Test Author <test@example.com>
 * @version 1.0.0
 */

declare(strict_types=1);

namespace Demo\SyntaxHighlight;

use Exception;
use InvalidArgumentException;

// ============================================================
// Константы и настройки
// ============================================================
const APP_NAME    = 'SyntaxHighlighter Demo';
const APP_VERSION = '1.0.0';
const DEBUG_MODE  = true;

// ============================================================
// Класс с демонстрационной логикой
// ============================================================
interface Renderable
{
    public function render(): string;
}

abstract class BaseComponent implements Renderable
{
    protected array $attributes = [];

    public function __construct(array $attributes = [])
    {
        $this->attributes = $attributes;
    }

    public function attr(string $name, $default = null)
    {
        return $this->attributes[$name] ?? $default;
    }

    abstract public function render(): string;
}

final class Button extends BaseComponent
{
    public function render(): string
    {
        $label = htmlspecialchars((string) $this->attr('label', 'Click me'), ENT_QUOTES, 'UTF-8');
        $class = htmlspecialchars((string) $this->attr('class', 'btn'), ENT_QUOTES, 'UTF-8');
        $id    = htmlspecialchars((string) $this->attr('id', 'btn-default'), ENT_QUOTES, 'UTF-8');

        return sprintf(
            '<button id="%s" class="%s" data-action="%s">%s</button>',
            $id,
            $class,
            htmlspecialchars((string) $this->attr('action', 'none'), ENT_QUOTES, 'UTF-8'),
            $label
        );
    }
}

// ============================================================
// Утилиты
// ============================================================
function formatBytes(int $bytes, int $precision = 2): string
{
    $units = ['B', 'KB', 'MB', 'GB', 'TB'];
    $bytes = max($bytes, 0);
    $pow   = $bytes > 0 ? floor(log($bytes, 1024)) : 0;
    $pow   = min($pow, count($units) - 1);
    $bytes /= (1 << (10 * $pow));

    return round($bytes, $precision) . ' ' . $units[$pow];
}

function safeDivide(float $a, float $b): float
{
    if ($b == 0.0) {
        throw new InvalidArgumentException('Division by zero is not allowed.');
    }
    return $a / $b;
}

// ============================================================
// Обработка запроса
// ============================================================
$requestMethod = $_SERVER['REQUEST_METHOD'] ?? 'GET';
$items = [
    ['id' => 1, 'name' => 'Alpha',   'price' => 19.99,  'active' => true],
    ['id' => 2, 'name' => 'Beta',    'price' => 49.50,  'active' => false],
    ['id' => 3, 'name' => 'Gamma',   'price' => 5.00,   'active' => true],
    ['id' => 4, 'name' => 'Delta',   'price' => 120.75, 'active' => true],
];

$total = array_reduce($items, static fn (float $carry, array $item): float => $carry + $item['price'], 0.0);
$activeCount = count(array_filter($items, static fn (array $i): bool => $i['active']));

try {
    $average = safeDivide($total, (float) count($items));
} catch (InvalidArgumentException $e) {
    $average = 0.0;
    error_log($e->getMessage());
}

$button = new Button([
    'label'  => 'Обновить данные',
    'class'  => 'btn btn-primary',
    'id'     => 'refresh-btn',
    'action' => 'refresh',
]);
?>
<!DOCTYPE html>
<html lang="ru">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title><?= htmlspecialchars(APP_NAME, ENT_QUOTES, 'UTF-8') ?> v<?= APP_VERSION ?></title>
    <style>
        :root {
            --bg: #0f172a;
            --fg: #e2e8f0;
            --accent: #38bdf8;
            --card: #1e293b;
            --border: #334155;
        }

        * { box-sizing: border-box; margin: 0; padding: 0; }

        body {
            font-family: 'Segoe UI', system-ui, sans-serif;
            background: var(--bg);
            color: var(--fg);
            padding: 2rem;
            line-height: 1.6;
        }

        h1 { color: var(--accent); margin-bottom: 1rem; }

        .card {
            background: var(--card);
            border: 1px solid var(--border);
            border-radius: 8px;
            padding: 1.25rem;
            margin-bottom: 1rem;
            transition: transform 0.2s ease;
        }

        .card:hover { transform: translateY(-2px); }

        table {
            width: 100%;
            border-collapse: collapse;
            margin-top: 1rem;
        }

        th, td {
            text-align: left;
            padding: 0.5rem 0.75rem;
            border-bottom: 1px solid var(--border);
        }

        th { color: var(--accent); }

        .btn {
            cursor: pointer;
            border: none;
            border-radius: 6px;
            padding: 0.6rem 1.2rem;
            font-size: 0.95rem;
            transition: opacity 0.2s;
        }

        .btn-primary {
            background: var(--accent);
            color: #0f172a;
            font-weight: 600;
        }

        .btn-primary:hover { opacity: 0.85; }

        .badge {
            display: inline-block;
            padding: 0.15rem 0.5rem;
            border-radius: 999px;
            font-size: 0.75rem;
        }

        .badge-on  { background: #166534; color: #bbf7d0; }
        .badge-off { background: #7f1d1d; color: #fecaca; }
    </style>
</head>
<body>
    <h1><?= htmlspecialchars(APP_NAME, ENT_QUOTES, 'UTF-8') ?></h1>

    <div class="card">
        <p><strong>Метод запроса:</strong> <?= htmlspecialchars($requestMethod, ENT_QUOTES, 'UTF-8') ?></p>
        <p><strong>Всего позиций:</strong> <?= count($items) ?></p>
        <p><strong>Активных:</strong> <?= $activeCount ?></p>
        <p><strong>Сумма:</strong> $<?= number_format($total, 2) ?></p>
        <p><strong>Средняя цена:</strong> $<?= number_format($average, 2) ?></p>
    </div>

    <div class="card">
        <table id="items-table">
            <thead>
                <tr>
                    <th>#</th>
                    <th>Название</th>
                    <th>Цена</th>
                    <th>Статус</th>
                </tr>
            </thead>
            <tbody>
                <?php foreach ($items as $index => $item): ?>
                    <tr data-id="<?= (int) $item['id'] ?>">
                        <td><?= $index + 1 ?></td>
                        <td><?= htmlspecialchars($item['name'], ENT_QUOTES, 'UTF-8') ?></td>
                        <td>$<?= number_format($item['price'], 2) ?></td>
                        <td>
                            <?php if ($item['active']): ?>
                                <span class="badge badge-on">Активен</span>
                            <?php else: ?>
                                <span class="badge badge-off">Неактивен</span>
                            <?php endif; ?>
                        </td>
                    </tr>
                <?php endforeach; ?>
            </tbody>
        </table>
    </div>

    <div class="card">
        <?= $button->render() ?>
        <span id="status-message" style="margin-left: 1rem; color: var(--accent);"></span>
    </div>

    <script>
        (function () {
            'use strict';

            const config = {
                apiUrl: '/api/items',
                timeout: 5000,
                retries: 3
            };

            /**
             * Простой fetch с таймаутом
             */
            async function fetchWithTimeout(url, options = {}, timeout = config.timeout) {
                const controller = new AbortController();
                const timer = setTimeout(() => controller.abort(), timeout);

                try {
                    const response = await fetch(url, {
                        ...options,
                        signal: controller.signal
                    });
                    if (!response.ok) {
                        throw new Error(`HTTP ${response.status}: ${response.statusText}`);
                    }
                    return await response.json();
                } finally {
                    clearTimeout(timer);
                }
            }

            function setStatus(text, isError = false) {
                const el = document.getElementById('status-message');
                if (!el) return;
                el.textContent = text;
                el.style.color = isError ? '#f87171' : '#38bdf8';
            }

            function updateTable(rows) {
                const tbody = document.querySelector('#items-table tbody');
                if (!tbody) return;

                tbody.innerHTML = '';

                rows.forEach((row, idx) => {
                    const tr = document.createElement('tr');
                    tr.dataset.id = row.id;
                    tr.innerHTML = `
                        <td>${idx + 1}</td>
                        <td>${escapeHtml(row.name)}</td>
                        <td>$${Number(row.price).toFixed(2)}</td>
                        <td>
                            <span class="badge ${row.active ? 'badge-on' : 'badge-off'}">
                                ${row.active ? 'Активен' : 'Неактивен'}
                            </span>
                        </td>
                    `;
                    tbody.appendChild(tr);
                });
            }

            function escapeHtml(str) {
                return String(str)
                    .replace(/&/g, '&amp;')
                    .replace(/</g, '&lt;')
                    .replace(/>/g, '&gt;')
                    .replace(/"/g, '&quot;')
                    .replace(/'/g, '&#39;');
            }

            async function loadItems(attempt = 1) {
                try {
                    setStatus('Загрузка...');
                    const data = await fetchWithTimeout(config.apiUrl);
                    updateTable(data.items || []);
                    setStatus('Данные обновлены');
                } catch (err) {
                    console.error('[loadItems] Ошибка:', err);

                    if (attempt < config.retries) {
                        const delay = Math.pow(2, attempt) * 500;
                        setStatus(`Повтор через ${delay}ms...`, true);
                        setTimeout(() => loadItems(attempt + 1), delay);
                    } else {
                        setStatus('Не удалось загрузить данные', true);
                    }
                }
            }

            document.addEventListener('DOMContentLoaded', () => {
                const btn = document.getElementById('refresh-btn');

                if (btn) {
                    btn.addEventListener('click', () => {
                        loadItems();
                    });
                }

                // Демонстрационный лог
                const log = {
                    appName: 'SyntaxHighlighter Demo',
                    version: '1.0.0',
                    timestamp: new Date().toISOString()
                };
                console.table(log);

                // Регистрация service worker (если есть)
                if ('serviceWorker' in navigator) {
                    navigator.serviceWorker
                        .register('/sw.js')
                        .catch((e) => console.warn('SW registration failed:', e));
                }
            });
        })();
    </script>
</body>
</html>