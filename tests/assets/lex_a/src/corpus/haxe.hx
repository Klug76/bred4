package sample;

import haxe.ds.StringMap;

@:structInit
class Point {
    public var x:Float;
    public var y:Float;

    public function new(x:Float, y:Float) {
        this.x = x;
        this.y = y;
    }
}

class Main {
    static function sum(values:Array<Int>):Int {
        var total = 0;
        for (v in values) {
            total += v;
        }
        return total;
    }

    static function main() {
#if js
        trace("js target");
#else
        trace("other target");
#end
        var re = ~/^[a-z]+$/;
        if (re.match("hello")) {
            trace("matched");
        }
    }
}
