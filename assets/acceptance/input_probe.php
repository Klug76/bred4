<?php
$x = 1; // line comment
$s = "string value";
$h = <<<EOT
heredoc body $x
EOT;
/* block
   comment */
echo $s;
