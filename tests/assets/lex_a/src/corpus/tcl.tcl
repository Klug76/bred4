#!/usr/bin/env tclsh
namespace eval demo {
    variable count 0
}

proc bump {name {step 1}} {
    upvar 1 $name value
    incr value $step
    return $value
}

set all_signals [list]
lappend all_signals tb.clk tb.rst
lappend all_signals tb.bus\[7:0\]
foreach sig $all_signals {
    puts "signal: $sig"
}

set value 0
while {$value < 3} {
    bump value
}

if {[llength $all_signals] > 2} {
    puts "many"
} elseif {[string match tb.* $sig]} {
    puts "tb"
} else {
    puts "other"
}

switch -- $value {
    0 { puts zero }
    3 - 4 { puts small }
    default { puts many }
}

# line comment
set pattern {^tb\.[a-z0-9_]+$}
regexp $pattern "tb.clk" match
puts $match
