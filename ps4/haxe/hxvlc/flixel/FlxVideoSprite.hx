package hxvlc.flixel;

import flixel.FlxSprite;
import flixel.graphics.FlxGraphic;
import hxvlc.openfl.Video;

// PS4 stand-in for hxvlc's FlxVideoSprite
class FlxVideoSprite extends FlxSprite
{
  public var bitmap(default, null):Null<Video>;

  public var autoPause:Bool = true;

  public function new(x:Float = 0, y:Float = 0)
  {
    super(x, y);
    makeGraphic(1, 1, 0x00000000);

    bitmap = new Video();
    bitmap.onFormatSetup.add(function():Void
    {
      if (bitmap != null && bitmap.bitmapData != null)
      {
        loadGraphic(FlxGraphic.fromBitmapData(bitmap.bitmapData, false, null, false));
      }
    });
  }

  public function load(location:String, ?options:Array<String>):Bool
  {
    return bitmap != null && bitmap.load(location, options);
  }

  public function play():Bool
  {
    return bitmap != null && bitmap.play();
  }

  public function pause():Void
  {
    if (bitmap != null) bitmap.pause();
  }

  public function resume():Void
  {
    if (bitmap != null) bitmap.resume();
  }

  public function togglePaused():Void
  {
    if (bitmap != null) bitmap.togglePaused();
  }

  public function stop():Void
  {
    if (bitmap != null) bitmap.stop();
  }

  override public function destroy():Void
  {
    if (bitmap != null)
    {
      bitmap.dispose();
      bitmap = null;
    }
    super.destroy();
  }
}
