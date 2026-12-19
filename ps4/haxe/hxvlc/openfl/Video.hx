package hxvlc.openfl;

import lime.app.Event;
import openfl.display.BitmapData;

// PS4 stand-in for hxvlc's Video, decoded by the Orbis backend (AvPlayer)
@:cppFileCode('
extern "C" {
  int orbis_video_open(const char *path);
  int orbis_video_frame(unsigned char *rgba, int capacity);
  int orbis_video_probe();
  int orbis_video_width();
  int orbis_video_height();
  int orbis_video_state();
  void orbis_video_pause();
  void orbis_video_resume();
  double orbis_video_time();
  void orbis_video_seek(double milliseconds);
  void orbis_video_set_volume(double volume);
  void orbis_video_stop();
}
')
class Video
{
  static inline final STATE_PLAYING:Int = 1;
  static inline final STATE_PAUSED:Int = 2;
  static inline final STATE_ENDED:Int = 3;
  static inline final STATE_ERROR:Int = -1;

  /** Seconds to wait for the first frame before reporting an error. */
  static inline final OPEN_TIMEOUT:Float = 10.0;

  static var current:Null<Video> = null;

  public var bitmapData(default, null):Null<BitmapData> = null;

  public final onOpening:Event<Void->Void> = new Event<Void->Void>();
  public final onPlaying:Event<Void->Void> = new Event<Void->Void>();
  public final onPaused:Event<Void->Void> = new Event<Void->Void>();
  public final onStopped:Event<Void->Void> = new Event<Void->Void>();
  public final onFormatSetup:Event<Void->Void> = new Event<Void->Void>();
  public final onEndReached:Event<Void->Void> = new Event<Void->Void>();
  public final onEncounteredError:Event<String->Void> = new Event<String->Void>();

  /** Playback rate. AvPlayer plays at normal speed only; the value is kept for compatibility. */
  public var rate:Float = 1.0;

  public var volume(default, set):Float = 1.0;

  /** Position in milliseconds. */
  public var time(get, set):Int;

  public var isPlaying(get, never):Bool;

  var path:Null<String> = null;
  var running:Bool = false;
  var waited:Float = 0;
  var lastStamp:Float = 0;

  public function new() {}

  public function load(location:String, ?options:Array<String>):Bool
  {
    path = resolve(location);
    if (path == null)
    {
      onEncounteredError.dispatch('Video file not found: $location');
      return false;
    }
    return true;
  }

  public function play():Bool
  {
    if (path == null) return false;
    if (current != null && current != this) current.stop();
    current = this;

    onOpening.dispatch();
    var opened:Int = untyped __cpp__('orbis_video_open({0}.utf8_str())', path);
    if (opened != 1)
    {
      current = null;
      onEncounteredError.dispatch('The video could not be opened: $path');
      return false;
    }

    untyped __cpp__('orbis_video_set_volume({0})', volume);
    waited = 0;
    lastStamp = haxe.Timer.stamp();
    if (!running)
    {
      running = true;
      flixel.FlxG.signals.preDraw.add(update);
    }
    onPlaying.dispatch();
    return true;
  }

  public function pause():Void
  {
    if (current != this) return;
    untyped __cpp__('orbis_video_pause()');
    onPaused.dispatch();
  }

  public function resume():Void
  {
    if (current != this) return;
    untyped __cpp__('orbis_video_resume()');
    onPlaying.dispatch();
  }

  public function togglePaused():Void
  {
    if (isPlaying) pause();
    else resume();
  }

  public function stop():Void
  {
    if (running)
    {
      running = false;
      flixel.FlxG.signals.preDraw.remove(update);
    }
    if (current == this)
    {
      untyped __cpp__('orbis_video_stop()');
      current = null;
      onStopped.dispatch();
    }
  }

  public function dispose():Void
  {
    stop();
    bitmapData = null; // owned by the sprite's FlxGraphic, which disposes it
  }

  function update():Void
  {
    if (current != this) return;

    var state:Int = untyped __cpp__('orbis_video_state()');
    if (state == STATE_ERROR)
    {
      stop();
      onEncounteredError.dispatch('Video playback failed: $path');
      return;
    }
    if (state == STATE_ENDED)
    {
      stop();
      onEndReached.dispatch();
      return;
    }
    if (state != STATE_PLAYING) return;

    var now = haxe.Timer.stamp();
    var delta = now - lastStamp;
    lastStamp = now;

    if (bitmapData == null)
    {
      var known:Int = untyped __cpp__('orbis_video_probe()');
      if (known == 1)
      {
        var width:Int = untyped __cpp__('orbis_video_width()');
        var height:Int = untyped __cpp__('orbis_video_height()');
        bitmapData = new BitmapData(width, height, true, 0xFF000000);
        onFormatSetup.dispatch();
      }
      else
      {
        waited += delta;
        if (waited > OPEN_TIMEOUT)
        {
          stop();
          onEncounteredError.dispatch('No video frames after ${OPEN_TIMEOUT}s: $path');
        }
      }
      return;
    }

    @:privateAccess
    {
      var image = bitmapData.image;
      if (image == null || image.buffer == null || image.buffer.data == null) return;
      var bytes = image.buffer.data.buffer;
      var copied:Int = untyped __cpp__('orbis_video_frame((unsigned char *){0}->getBase(), {1})', bytes.getData(), bytes.length);
      if (copied == 1) image.version++;
    }
  }

  static function resolve(location:String):Null<String>
  {
    if (location == null || location.length == 0) return null;

    var candidate:Null<String> = null;
    try
    {
      if (openfl.Assets.exists(location)) candidate = openfl.Assets.getPath(location);
    }
    catch (e:Dynamic) {}

    if (candidate == null)
    {
      var plain = location;
      var colon = plain.indexOf(":");
      if (colon > 0 && plain.indexOf("/") > colon) plain = plain.substr(colon + 1);
      candidate = StringTools.startsWith(plain, "/") ? plain : ApplicationMain.DATA_ROOT + plain;
    }

    return sys.FileSystem.exists(candidate) ? candidate : null;
  }

  function get_time():Int
  {
    if (current != this) return 0;
    var value:Float = untyped __cpp__('orbis_video_time()');
    return Std.int(value);
  }

  function set_time(value:Int):Int
  {
    if (current == this) untyped __cpp__('orbis_video_seek({0})', value);
    return value;
  }

  function get_isPlaying():Bool
  {
    if (current != this) return false;
    var state:Int = untyped __cpp__('orbis_video_state()');
    return state == STATE_PLAYING;
  }

  function set_volume(value:Float):Float
  {
    volume = value;
    if (current == this) untyped __cpp__('orbis_video_set_volume({0})', value);
    return value;
  }
}
