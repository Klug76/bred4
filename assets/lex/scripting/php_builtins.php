<?php

namespace Demo;

use App\Service\UserService;

$service = new UserService();
$qualified = new \App\Model\User('demo');
$global = new \DateTime('2026-11-12');

class User
{
    public function __construct(public string $name)
    {
    }
}

$user = new User('demo');
$dates = new DateTime('2026-11-12');
$stack = new SplStack();
$map = new ArrayObject(['a' => 1]);
$pdo = new PDO('sqlite::memory:');
$closure = static function (int $x): int { return $x + 1; };

$len = strlen($user->name);
$json = json_encode(['date' => $dates->format('c'), 'len' => $len]);
$mapped = array_map($closure, [1, 2, 3]);

try {
    $pdo->setAttribute(PDO::ATTR_ERRMODE, PDO::ERRMODE_EXCEPTION);
} catch (PDOException $e) {
    echo Exception::class, "\n";
}
