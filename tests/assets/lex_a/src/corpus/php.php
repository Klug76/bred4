<!DOCTYPE html>
<html>
<head>
<style>
body { margin: 0; color: #333; }
.notice { border-left: 3px solid #36f; }
</style>
</head>
<body>
<div class="notice"><?= htmlspecialchars($message) ?></div>
<?php
namespace App;

// line comment
# hash comment
/* block comment */
function greet(string $name): string
{
    return "Hello, $name!";
}

$items = [1, 2, 3];
foreach ($items as $i) {
    echo $i * 2;
}

$html = <<<HTML
<div class="greeting">Hello</div>
HTML;

$sql = <<<'SQL'
SELECT * FROM users WHERE id = 1;
SQL;

$obj = new \DateTime('now');
?>
<script>
var x = 1; // embedded js
document.querySelector('.notice');
</script>
</body>
</html>
