Чтобы улучшить текущую подсветку SystemVerilog в bred4 под задачи FPGA и уложиться в ограничения собственного Pike-VM (без тяжелого бэктрекинга и сложных PCRE-проверок), удобнее всего расширять существующую TextMate-грамматику точечными правилами с четкими скоупами.
Ниже — основные зоны, которые обычно дают самый заметный прирост читаемости RTL-кода в легких TextMate-грамматиках, и правила для них.

1. Что стоит добавить для FPGA и RTL-разработки


Категория	Примеры в коде	Зачем выделять	Скоуп TextMate
Атрибуты синтеза	(* mark_debug = "true", ram_style = "block" *)	В FPGA-проектах (Vivado, Quartus) их много; без отдельного правила они выглядят как обычные скобки и умножение.	meta.attribute.systemverilog / storage.modifier
Неразмерные литералы SV	'0, '1, 'x, 'z, 'X, 'Z	Стандартные Verilog-правила ловят 4'b0, но часто пропускают чистое '0 или '1, которое в SV используется повсеместно.	constant.numeric.systemverilog
Неблокирующее присваивание и битовые операции	<=, ===, !==, ==?, !=?, ->, <<, >>, <<<, >>>	Позволяет визуально отличать <= в always_ff от сравнения <= внутри if (...) (если позволяет контекст) или просто выделять операторы.	keyword.operator.assignment.nonblocking
Директивы и вызовы макросов	`define, `ifdef, `timescale, `MY_WIDTH	Отделение директив компилятора от пользовательских вызовов макросов `MACRO(...) улучшает чтение параметризованного RTL.	keyword.control.directive и entity.name.function.preprocessor
Системные функции синтеза и верификации	$clog2, $bits, $signed, $unsigned, $readmemh, $readmemb, $display, $finish, $fatal	Полезно разделить синтезируемые функции ($clog2, $bits) и отладочные ($display, $stop).	support.function.systemverilog
Утверждения (SVA)	assert, assume, cover, property, sequence, endproperty, endsequence, `	->, 	=>, ##`
Конструкции пакетного и интерфейсного уровня	interface, endinterface, modport, package, endpackage, import, ::, typedef, enum, struct, union, packed	Визуально отделяет описание типов и интерфейсов от поведенческой логики.	storage.type / keyword.control


2. Готовые фрагменты правил (совместимые с Pike-VM)

Эти правила написаны без lookbehind/lookahead, чтобы компилироваться в линейный автомат без лишних ветвлений:

Атрибуты синтеза (* ... *)

Ставить выше правил для скобок и операторов *:
json
{
  "name": "meta.attribute.systemverilog",
  "begin": "\\(\\*",
  "end": "\\*\\)",
  "beginCaptures": { "0": { "name": "punctuation.definition.attribute.begin.systemverilog" } },
  "endCaptures": { "0": { "name": "punctuation.definition.attribute.end.systemverilog" } },
  "patterns": [
    { "include": "#strings" },
    {
      "match": "\\b[a-zA-Z_][a-zA-Z0-9_$]*\\b",
      "name": "entity.other.attribute-name.systemverilog"
    }
  ]
}
Use code with caution.

Полный набор числовых литералов (включая '0, '1 и вещественные)

json
{
  "patterns": [
    {
      "name": "constant.numeric.sized.systemverilog",
      "match": "\\b[0-9][0-9_]*\\s*'[sS]?[bBoOdDhH][0-9a-fA-F_xXzZ?]+\\b"
    },
    {
      "name": "constant.numeric.unsized.systemverilog",
      "match": "'[sS]?[bBoOdDhH][0-9a-fA-F_xXzZ?]+\\b"
    },
    {
      "name": "constant.numeric.fill.systemverilog",
      "match": "'[01xXzZ]\\b"
    },
    {
      "name": "constant.numeric.decimal.systemverilog",
      "match": "\\b[0-9][0-9_]*(\\.[0-9][0-9_]*)?([eE][+-]?[0-9_]+)?\\b"
    }
  ]
}
Use code with caution.

Директивы компилятора и вызовы макросов

json
{
  "patterns": [
    {
      "name": "keyword.control.directive.systemverilog",
      "match": "`(?:define|undef|undefineall|ifdef|ifndef|elsif|else|endif|include|timescale|default_nettype|resetall|celldefine|endcelldefine|pragma|line|begin_keywords|end_keywords)\\b"
    },
    {
      "name": "entity.name.function.macro.systemverilog",
      "match": "`[a-zA-Z_][a-zA-Z0-9_$]*\\b"
    }
  ]
}
Use code with caution.

Заголовки модулей, интерфейсов и пакетов (подсветка имени сущности)

Позволяет подсветить само имя модуля/пакета при объявлении (module my_axi_master ...):
json
{
  "match": "\\b(module|macromodule|interface|package|program|class)\\s+([a-zA-Z_][a-zA-Z0-9_$]*)",
  "captures": {
    "1": { "name": "keyword.control.systemverilog" },
    "2": { "name": "entity.name.type.module.systemverilog" }
  }
}
Use code with caution.

3. Референсы, откуда удобно брать свежие списки токенов

• mshr-h/vscode-verilog-hdl-support — одна из самых аккуратных TextMate-грамматик (syntaxes/systemverilog.tmLanguage.json), хорошо структурирована по секциям (keywords, storage, support, operators).
• eirikpre/VSCode-SystemVerilog — расширенная грамматика с богатым покрытием UVM, SVA и системных задач.
Если пришлёте текущий файл грамматики SystemVerilog из bred4 (или укажете, какие именно конструкции сейчас не подсвечиваются), я могу подготовить готовый патч под ваш формат таблиц и набор скоупов.
AI responses may include mistakes. Learn more
Files unavailable
Uploaded files and shared tabs are removed from shared threads
23:23
Присланная грамматика уже очень добротная (это расширенная версия от mshr-h / eirikpre), но при внимательном разборе кода systemverilog.tmLanguage.json в ней есть несколько реальных багов приоритетов и пропущенных конструкций, которые портят подсветку в реальном FPGA-коде.
Ниже — разбор конкретных проблем вашего файла и точечные улучшения, которые можно внести прямо сейчас.

1. Реальные баги в текущей грамматике (стоит исправить в первую очередь)


А. Директивы компилятора спрятаны внутри #constants (слишком низкий приоритет)

Сейчас #compiler-directives вызывается только внутри #constants (строка 24 в корневом patterns — почти в самом конце).
• Что ломается: конструкция `ifdef SYNTHESIS или `define WIDTH 8 сперва попадает под правила #keywords, #module-no-parameters или #functions, а не под препроцессор. Кроме того, вызовы макросов со скобками `ASSERT(...) съедаются правилом #functions как обычная функция вместо variable.other.constant.preprocessor.systemverilog.
• Как исправить: вынесите {"include": "#compiler-directives"} в корневой массив patterns сразу после #strings.

Б. Атрибуты синтеза (* ... *) стоят ПОСЛЕ #module-no-parameters и #operators

В корневом patterns секция #attributes стоит на 22-м месте.
• Что ломается: строки вида (* mark_debug = "true" *) logic [7:0] data; или (* keep = "true" *) перед инстансом модуля могут частично захватываться правилом #module-no-parameters или разбиваться на операторы ( и *.
• Как исправить: поднимите {"include": "#attributes"} в корневом patterns сразу после #compiler-directives (до #typedef и #keywords).

В. Конфликт <= (неблокирующее присваивание vs сравнение «меньше или равно»)

В секции #operators токен <= объявлен дважды:
1. В keyword.operator.assignment.systemverilog
2. В keyword.operator.comparison.systemverilog (ниже по списку, поэтому перекрывается первым).
• Как улучшить: если ваша цветовая тема раскрашивает assignment и comparison разными цветами, <= внутри if (a <= b) сейчас всегда красится как присваивание. В TextMate это решается отдельным правилом для if (...) / while (...) либо выделением <= в отдельный скоуп keyword.operator.assignment.nonblocking.systemverilog, чтобы визуально отличать <= от блокирующего =.

Г. Дубликат priority в #sv-control

В регулярном выражении #sv-control слово priority встречается дважды (...|priority|...|priority)\b). В Pike-VM это создает лишнее состояние в автомате.

Д. Опечатка в имени скоупа в #assertion

В правиле #assertion для метки ассерта используется скоуп entity.name.goto-label.php (наследие копипаста из PHP-грамматики). В темах без fallback на entity.name он может не подхватиться — лучше заменить на entity.name.label.systemverilog.

2. Что можно добавить для FPGA и современного SystemVerilog (IEEE 1800-2017/2023)

1. Недостающие ключевые слова стандарта и верификации:
В #sv-control и #built-ins отсутствуют:
	• checker, endchecker (endchecker есть в sv-control-end, но checker отсутствует в sv-control!)
	• let, restrict, assume, assert, cover (сейчас assert/assume/cover/restrict ловятся только если перед ними есть метка label: assert ...; безымянный assert property (...) не подсвечивается как SVA!)
	• interconnect, nettype, soft, implements, global, accept_on, reject_on, sync_accept_on, sync_reject_on, eventually, s_eventually, always, s_always, until, s_until, until_with, s_until_with, implies, iff, nexttime, s_nexttime.
2. Инстанцирование модулей с import в заголовке:
В современном SV часто пишут:systemverilog
module my_ip
  import my_pkg::*;
#(
  parameter int WIDTH = 32
) (
  input logic clk
);
Use code with caution.
В вашем #module-declaration включен #imports, но import требует ; в конце, а module-parameters начинается с ^[ \t]*\b.... Если в файле есть инстанс модуля на той же строке после generate или if (...) u_inst #(...), якорь ^ в module-parameters не сработает.
3. Разделение синтезируемых и верификационных системных функций (#system-tf):
Сейчас все $... свалены в один support.function.systemverilog. Для FPGA очень удобно выделить синтезируемые/константные функции ($clog2, $bits, $size, $dimensions, $unpacked_dimensions, $left, $right, $low, $high, $increment, $signed, $unsigned, $cast, $itor, $rtoi, $bitstoreal, $realtobits, $readmemh, $readmemb) в отдельный скоуп (например, support.function.builtin.systemverilog), а отладочные/симуляционные ($display, $write, $strobe, $monitor, $finish, $stop, $fatal, $error, $warning, $info, $time, $realtime, $urandom, $urandom_range, $value$plusargs, $test$plusargs) — в support.function.systemverilog.
4. Предопределённые макросы и директивы UVM/RTL:
В #compiler-directives стоит добавить `undef, `pragma, `begin_keywords, `end_keywords (часть уже есть), а также стандартные макросы `__FILE__, `__LINE__ и часто используемые UVM-макросы (`uvm_info, `uvm_error, `uvm_fatal, `uvm_warning, `uvm_component_utils, `uvm_object_utils, `uvm_field_int) как support.function.macro.uvm.systemverilog.
5. Проверка соответствия language-configuration.json и bred4:
В language-configuration.json у вас прописаны пары ["checker", "endchecker"] и ["randcase", "endcase"] — убедитесь, что структурный анализатор баланса в bred4 учитывает эти же пары (особенно checker/endchecker, которого не хватало в sv-control), чтобы не ловить ложные красные подчеркивания.

Готовый фрагмент правок для systemverilog.tmLanguage.json

1. Обновите начало корневого массива patterns (выносим директивы и атрибуты наверх):
json
  "patterns": [
    { "include": "#comments" },
    { "include": "#strings" },
    { "include": "#compiler-directives" },
    { "include": "#attributes" },
    { "include": "#typedef-enum-struct-union" },
Use code with caution.
2. Добавьте безымянные SVA-утверждения и checker в #sv-control / #assertion:
json
    "assertion": {
      "patterns": [
        {
          "match": "\\b([a-zA-Z_][a-zA-Z0-9_$]*)[ \\t\\r\\n]*(:)[ \\t\\r\\n]*(assert|assume|cover|restrict)\\b",
          "captures": {
            "1": { "name": "entity.name.label.systemverilog" },
            "2": { "name": "keyword.operator.systemverilog" },
            "3": { "name": "keyword.sva.systemverilog" }
          }
        },
        {
          "match": "\\b(assert|assume|cover|restrict)(?=[ \\t\\r\\n]*(?:property|sequence|final|#0|\\())\\b",
          "name": "keyword.sva.systemverilog"
        }
      ]
    },
Use code with caution.
3. Разделите #system-tf на синтезируемые и симуляционные:
json
    "system-tf": {
      "patterns": [
        {
          "match": "(?<![a-zA-Z0-9_$])\\$(?:clog2|bits|size|dimensions|unpacked_dimensions|left|right|low|high|increment|signed|unsigned|cast|itor|rtoi|bitstoreal|realtobits|shortrealtobits|bitstoshortreal|readmemh|readmemb|writememh|writememb)(?![a-zA-Z0-9_$])",
          "name": "support.function.builtin.systemverilog"
        },
        {
          "match": "(?<![a-zA-Z0-9_$])\\$[a-zA-Z0-9_$]+(?![a-zA-Z0-9_$])",
          "name": "support.function.systemverilog"
        }
      ]
    },
Use code with caution.
4. Уточните неблокирующее присваивание в #operators (если тема поддерживает отдельный цвет для assignment.nonblocking):
json
        {
          "match": "<=",
          "name": "keyword.operator.assignment.nonblocking.systemverilog"
        },
        {
          "match": "\\+=|-=|/=|\\*=|%=|&=|\\|=|\\^=|>>>=|>>=|<<<=|<<=|=",
          "name": "keyword.operator.assignment.systemverilog"
        },
Use code with caution.
Могу помочь довести это до готового коммита в bred4, если уточните:
• Как устроен маппинг скоупов в цвета в вашей теме (какие имена скоупов поддерживаются в палитре bred4, чтобы новые скоупы вроде keyword.sva или support.function.builtin точно получили свой цвет)?
• Нужно ли проверить совместимость lookbehind-выражений ((?<![a-zA-Z0-9_$]), (?<=})) в этой грамматике с вашим Pike-VM (в стандартном Pike-VM без расширений lookbehind может не компилироваться или игнорироваться)?