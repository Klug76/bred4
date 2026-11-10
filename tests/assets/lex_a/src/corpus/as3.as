package sample {
    import flash.display.Sprite;
    import flash.events.Event;

    public class Main extends Sprite {
        private var count:int = 0;

        public function Main() {
            addEventListener(Event.ADDED_TO_STAGE, onAdded);
        }

        private function onAdded(event:Event):void {
            // start
            var label:String = "count: " + count;
            trace(label);
        }
    }
}
