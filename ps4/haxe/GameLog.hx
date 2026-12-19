package;

import sys.FileSystem;
import sys.io.File;
import sys.io.FileOutput;
import sys.thread.Mutex;

class GameLog
{
  public static final PATH:String = ApplicationMain.DATA_ROOT + "logs/game_log.txt";
  static final OLD_PATH:String = ApplicationMain.DATA_ROOT + "logs/game_log.old.txt";
  static final MAX_SIZE:Int = 2 * 1024 * 1024;

  static var output:Null<FileOutput> = null;
  static var started:Float = 0;
  static var hook:Null<Dynamic->?haxe.PosInfos->Void> = null;
  static var previous:Null<Dynamic->?haxe.PosInfos->Void> = null;
  static final ansi = ~/\x1b\[[0-9;]*m/g;
  // the stall profiler writes from its own thread
  static final lock:Mutex = new Mutex();

  public static function isOpen():Bool
  {
    return output != null;
  }

  public static function init():Void
  {
    if (output != null) return;
    started = haxe.Timer.stamp();

    try
    {
      var folder = ApplicationMain.DATA_ROOT + "logs";
      if (!FileSystem.exists(folder)) FileSystem.createDirectory(folder);
      if (FileSystem.exists(PATH) && FileSystem.stat(PATH).size > MAX_SIZE)
      {
        if (FileSystem.exists(OLD_PATH)) FileSystem.deleteFile(OLD_PATH);
        FileSystem.rename(PATH, OLD_PATH);
      }
      output = File.append(PATH, false);
    }
    catch (e:Dynamic)
    {
      output = null;
      return;
    }

    write("INFO", "=== Funkin' Native starting ===");
    write("INFO", "Native port by KSOFCC from Roberix Studios");
    write("INFO", "Friday Night Funkin' 0.8.7 - Haxe, HaxeFlixel, OpenFL, Lime (Orbis backend)");
    write("INFO", "build: " + #if funkin_native_release "release" #else "development" #end);
  }

  public static function write(level:String, message:String):Void
  {
    if (output == null) return;

    var ms = Std.int((haxe.Timer.stamp() - started) * 1000);
    var stamp = "[" + pad(Std.int(ms / 3600000), 2) + ":" + pad(Std.int(ms / 60000) % 60, 2) + ":" + pad(Std.int(ms / 1000) % 60, 2) + "."
      + pad(ms % 1000, 3) + "] [" + StringTools.rpad(level, " ", 5) + "] ";

    var line = stamp + message + "\n";
    lock.acquire();
    try
    {
      if (output != null)
      {
        output.writeString(line);
        output.flush();
      }
    }
    catch (e:Dynamic) {}
    lock.release();
  }

  public static function hookTrace():Void
  {
    if (output == null) return;
    if (hook != null && Reflect.compareMethods(haxe.Log.trace, hook)) return;

    var chained = haxe.Log.trace;
    previous = chained;
    hook = function(value:Dynamic, ?infos:haxe.PosInfos):Void
    {
      var text = ansi.replace(haxe.Log.formatOutput(value, infos), "");
      var level = levelOf(text);
      // release builds keep only warnings and errors
      #if funkin_native_release
      if (level != "INFO" || keepInRelease(text)) write(level, text);
      #else
      write(level, text);
      #end
      if (chained != null) chained(value, infos);
    };
    haxe.Log.trace = hook;
  }

  // traces kept in release builds too
  static final RELEASE_KEYWORDS:Array<String> = ["cutscene", "dialogue", "conversation", "countdown", "started song", ".hxc", "polymod"];

  static function keepInRelease(text:String):Bool
  {
    var lower = text.toLowerCase();
    for (keyword in RELEASE_KEYWORDS)
    {
      if (lower.indexOf(keyword) >= 0) return true;
    }
    return false;
  }

  static function levelOf(text:String):String
  {
    var upper = text.toUpperCase();
    if (upper.indexOf("ERROR") >= 0 || upper.indexOf("FAILED") >= 0 || upper.indexOf("EXCEPTION") >= 0) return "ERROR";
    if (upper.indexOf("WARN") >= 0) return "WARN";
    return "INFO";
  }

  static inline function pad(value:Int, width:Int):String
  {
    return StringTools.lpad(Std.string(value), "0", width);
  }
}
