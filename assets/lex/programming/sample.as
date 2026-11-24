// Bred4 visual sample for the ActionScript 3 grammar.
package com.bred4.sample
{
    import flash.display.Sprite;
    import flash.events.Event;
    import flash.utils.getTimer;

    public class Demo extends Sprite implements IDisposable
    {
        public static const VERSION:String = "1.0";
        private var _frames:uint = 0;
        private var _name:String;

        public function Demo(name:String = "demo")
        {
            _name = name;
            addEventListener(Event.ENTER_FRAME, onFrame);
        }

        private function onFrame(event:Event):void
        {
            _frames++;
            var elapsed:Number = getTimer() / 1000;
            if (elapsed > 10 && _frames > 0) {
                trace("frames: " + _frames, 'elapsed', elapsed);
            }
        }

        public function dispose():void
        {
            removeEventListener(Event.ENTER_FRAME, onFrame);
        }
    }
}
