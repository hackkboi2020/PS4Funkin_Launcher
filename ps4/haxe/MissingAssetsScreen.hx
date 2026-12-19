package;

import openfl.display.Bitmap;
import openfl.display.BitmapData;
import openfl.display.Sprite;
import openfl.display.Stage;
import openfl.events.Event;
import openfl.geom.Rectangle;
import sys.FileSystem;

// First-run screen when the game data is missing.
class MissingAssetsScreen
{
  static final REQUIRED:Array<String> = [
    "assets/data/levels/week1.json",
    "assets/images/gfDanceTitle.png",
    "assets/shared/images/characters/bf/spritemap1.png",
    "assets/fonts/vcr.ttf",
    "assets/fonts/vcr-bmp.png",
    "assets/fonts/vcr-bmp.fnt"
  ];

  // files the game can't run without, from the data kit's assets_index.txt
  static final CRITICAL_FOLDERS:Array<String> = ["assets/fonts/"];
  static final SHOWN:Int = 8;

  static final WIDTH:Int = 1920;
  static final HEIGHT:Int = 1080;
  static final LEFT:Int = 160;
  static final RIGHT:Int = 1760;

  static final BACK_TOP:Int = 0x7B3FB8;
  static final BACK_BOTTOM:Int = 0x45207A;
  static final OUTLINE:Int = 0xFF000000;
  static final BRIGHT:Int = 0xFFFFFFFF;
  static final TEXT:Int = 0xFFFFFFFF;
  static final DIM:Int = 0xFFE8DCF7;
  static final FAINT:Int = 0xFFD8C8EE;

  static var canvas:BitmapData;
  static var lastCheck:Float = 0;
  static var lastMissing:Int = -1;
  static var indexChecked:Bool = false;
  static var partial:Bool = false;

  public static function missingFiles():Array<String>
  {
    var missing:Array<String> = [];
    for (path in REQUIRED)
    {
      if (!FileSystem.exists(ApplicationMain.DATA_ROOT + path)) missing.push(path);
    }
    var found = REQUIRED.length - missing.length;
    for (path in indexedFiles())
    {
      var critical = false;
      for (folder in CRITICAL_FOLDERS) if (StringTools.startsWith(path, folder)) critical = true;
      if (critical && missing.indexOf(path) < 0 && !FileSystem.exists(ApplicationMain.DATA_ROOT + path)) missing.push(path);
    }
    partial = found > 0;
    return missing;
  }

  // assets_index.txt lists every file the data kit produced
  static function indexedFiles():Array<String>
  {
    var index = ApplicationMain.DATA_ROOT + "assets_index.txt";
    var files:Array<String> = [];
    try
    {
      if (!FileSystem.exists(index)) return files;
      for (line in sys.io.File.getContent(index).split("\n"))
      {
        var path = StringTools.trim(line);
        if (path.length > 0) files.push(path);
      }
    }
    catch (e:Dynamic)
    {
      trace('assets: could not read assets_index.txt ($e)');
    }
    if (!indexChecked)
    {
      indexChecked = true;
      var gaps = [for (path in files) if (!FileSystem.exists(ApplicationMain.DATA_ROOT + path)) path];
      if (gaps.length > 0)
        trace('assets: ${gaps.length} of ${files.length} files in assets_index.txt are missing on the console, first: ' + gaps.slice(0, 20).join(", "));
      else if (files.length > 0)
        trace('assets: all ${files.length} files in assets_index.txt are present');
    }
    return files;
  }

  public static function show(stage:Stage):Void
  {
    for (folder in ["", "logs", "mods"])
    {
      try
      {
        var path = ApplicationMain.DATA_ROOT + folder;
        if (!FileSystem.exists(path)) FileSystem.createDirectory(path);
      }
      catch (e:Dynamic) {}
    }

    canvas = new BitmapData(WIDTH, HEIGHT, false, 0xFF000000);
    var root = new Sprite();
    root.addChild(new Bitmap(canvas));
    stage.addChild(root);

    redraw(missingFiles());
    lastCheck = haxe.Timer.stamp();
    stage.addEventListener(Event.ENTER_FRAME, function(_)
    {
      var now = haxe.Timer.stamp();
      if (now - lastCheck < 2.0) return;
      lastCheck = now;
      var missing = missingFiles();
      if (missing.length != lastMissing) redraw(missing);
    });
  }

  static function redraw(missing:Array<String>):Void
  {
    lastMissing = missing.length;
    background();

    text("Funkin' Native", LEFT, 110, 3, DIM);
    rule(160);

    var y = 220;
    if (missing.length == 0)
    {
      y = text("Game assets found", LEFT, y, 6, BRIGHT) + 40;
      text("Close the game from the PS button and open it again.", LEFT, y, 3, TEXT);
    }
    else
    {
      if (partial)
      {
        y = text("Game assets incomplete", LEFT, y, 6, BRIGHT) + 30;
        y = text("Some files did not reach the console. Copy the assets folder again.", LEFT, y, 3, TEXT) + 60;
      }
      else
      {
        y = text("Game assets not found", LEFT, y, 6, BRIGHT) + 30;
        y = text("Copy your own assets folder from FNF 0.8.7 to the console.", LEFT, y, 3, TEXT) + 60;
      }

      y = step("1", "Connect with FTP (GoldHEN, port 2121) or use a USB drive.", y);
      y = step("2", "Copy the folder to /data/FridayNative/assets", y);
      y = step("3", "Close the game from the PS button and open it again.", y) + 40;

      rule(y);
      y += 40;
      y = text("Missing files", LEFT, y, 3, DIM) + 24;
      for (path in missing.slice(0, SHOWN))
      {
        y = text("/data/FridayNative/" + path, LEFT, y, 2, FAINT) + 14;
      }
      if (missing.length > SHOWN) text("and " + (missing.length - SHOWN) + " more", LEFT, y, 2, FAINT);
    }

    rule(HEIGHT - 110);
    text("Checking again every 2 seconds", LEFT, HEIGHT - 80, 2, FAINT);
    var credit = "KSOFCC from Roberix Studios";
    text(credit, RIGHT - textWidth(credit, 2), HEIGHT - 80, 2, FAINT);
  }

  static function step(number:String, line:String, y:Int):Int
  {
    text(number, LEFT, y, 3, DIM);
    return text(line, LEFT + 60, y, 3, TEXT) + 28;
  }

  static function background():Void
  {
    var row = new Rectangle(0, 0, WIDTH, 1);
    for (y in 0...HEIGHT)
    {
      var t = y / (HEIGHT - 1);
      row.y = y;
      canvas.fillRect(row, 0xFF000000 | mix(BACK_TOP, BACK_BOTTOM, t));
    }
  }

  static function mix(a:Int, b:Int, t:Float):Int
  {
    var r = Std.int(((a >> 16) & 0xFF) * (1 - t) + ((b >> 16) & 0xFF) * t);
    var g = Std.int(((a >> 8) & 0xFF) * (1 - t) + ((b >> 8) & 0xFF) * t);
    var bl = Std.int((a & 0xFF) * (1 - t) + (b & 0xFF) * t);
    return (r << 16) | (g << 8) | bl;
  }

  static function rule(y:Int):Void
  {
    canvas.fillRect(new Rectangle(LEFT, y - 1, RIGHT - LEFT, 4), OUTLINE);
    canvas.fillRect(new Rectangle(LEFT + 1, y, RIGHT - LEFT - 2, 2), FAINT);
  }

  static function textWidth(value:String, scale:Int):Int
  {
    return value.length * 6 * scale - scale;
  }

  static function text(value:String, x:Int, y:Int, scale:Int, color:Int):Int
  {
    var border = scale > 4 ? 3 : 2;
    draw(value, x, y, scale, border, OUTLINE);
    draw(value, x, y, scale, 0, color);
    return y + 7 * scale;
  }

  static function draw(value:String, x:Int, y:Int, scale:Int, grow:Int, color:Int):Void
  {
    var advance = 6 * scale;
    var rect = new Rectangle(0, 0, scale + grow * 2, scale + grow * 2);
    for (i in 0...value.length)
    {
      var rows = glyph(value.charAt(i));
      if (rows != null)
      {
        for (row in 0...rows.length)
        {
          var bits = rows[row];
          for (column in 0...5)
          {
            if ((bits >> (4 - column)) & 1 == 1)
            {
              rect.x = x + column * scale - grow;
              rect.y = y + row * scale - grow;
              canvas.fillRect(rect, color);
            }
          }
        }
      }
      x += advance;
    }
  }

  static var glyphs:Map<String, Array<Int>> = null;

  static function glyph(char:String):Null<Array<Int>>
  {
    if (glyphs == null) buildGlyphs();
    var rows = glyphs.get(char);
    if (rows == null) rows = glyphs.get(char.toUpperCase());
    return rows;
  }

  static function buildGlyphs():Void
  {
    glyphs = new Map();
    var table:Array<Array<String>> = [
      ["A", "01110 10001 10001 11111 10001 10001 10001"], ["B", "11110 10001 10001 11110 10001 10001 11110"],
      ["C", "01110 10001 10000 10000 10000 10001 01110"], ["D", "11110 10001 10001 10001 10001 10001 11110"],
      ["E", "11111 10000 10000 11110 10000 10000 11111"], ["F", "11111 10000 10000 11110 10000 10000 10000"],
      ["G", "01110 10001 10000 10111 10001 10001 01111"], ["H", "10001 10001 10001 11111 10001 10001 10001"],
      ["I", "01110 00100 00100 00100 00100 00100 01110"], ["J", "00111 00010 00010 00010 00010 10010 01100"],
      ["K", "10001 10010 10100 11000 10100 10010 10001"], ["L", "10000 10000 10000 10000 10000 10000 11111"],
      ["M", "10001 11011 10101 10101 10001 10001 10001"], ["N", "10001 10001 11001 10101 10011 10001 10001"],
      ["O", "01110 10001 10001 10001 10001 10001 01110"], ["P", "11110 10001 10001 11110 10000 10000 10000"],
      ["Q", "01110 10001 10001 10001 10101 10010 01101"], ["R", "11110 10001 10001 11110 10100 10010 10001"],
      ["S", "01111 10000 10000 01110 00001 00001 11110"], ["T", "11111 00100 00100 00100 00100 00100 00100"],
      ["U", "10001 10001 10001 10001 10001 10001 01110"], ["V", "10001 10001 10001 10001 10001 01010 00100"],
      ["W", "10001 10001 10001 10101 10101 10101 01010"], ["X", "10001 10001 01010 00100 01010 10001 10001"],
      ["Y", "10001 10001 01010 00100 00100 00100 00100"], ["Z", "11111 00001 00010 00100 01000 10000 11111"],
      ["0", "01110 10001 10011 10101 11001 10001 01110"], ["1", "00100 01100 00100 00100 00100 00100 01110"],
      ["2", "01110 10001 00001 00010 00100 01000 11111"], ["3", "11111 00010 00100 00010 00001 10001 01110"],
      ["4", "00010 00110 01010 10010 11111 00010 00010"], ["5", "11111 10000 11110 00001 00001 10001 01110"],
      ["6", "00110 01000 10000 11110 10001 10001 01110"], ["7", "11111 00001 00010 00100 01000 01000 01000"],
      ["8", "01110 10001 10001 01110 10001 10001 01110"], ["9", "01110 10001 10001 01111 00001 00010 01100"],
      ["a", "00000 00000 01110 00001 01111 10001 01111"], ["b", "10000 10000 10110 11001 10001 10001 11110"],
      ["c", "00000 00000 01110 10000 10000 10001 01110"], ["d", "00001 00001 01101 10011 10001 10001 01111"],
      ["e", "00000 00000 01110 10001 11111 10000 01110"], ["f", "00110 01001 01000 11100 01000 01000 01000"],
      ["g", "00000 00000 01111 10001 10001 10001 01111 00001 01110"], ["h", "10000 10000 10110 11001 10001 10001 10001"],
      ["i", "00100 00000 01100 00100 00100 00100 01110"], ["j", "00010 00000 00110 00010 00010 00010 00010 10010 01100"],
      ["k", "10000 10000 10010 10100 11000 10100 10010"], ["l", "01100 00100 00100 00100 00100 00100 01110"],
      ["m", "00000 00000 11010 10101 10101 10001 10001"], ["n", "00000 00000 10110 11001 10001 10001 10001"],
      ["o", "00000 00000 01110 10001 10001 10001 01110"], ["p", "00000 00000 11110 10001 10001 10001 11110 10000 10000"],
      ["q", "00000 00000 01111 10001 10001 10001 01111 00001 00001"], ["r", "00000 00000 10110 11001 10000 10000 10000"],
      ["s", "00000 00000 01110 10000 01110 00001 11110"], ["t", "01000 01000 11100 01000 01000 01001 00110"],
      ["u", "00000 00000 10001 10001 10001 10011 01101"], ["v", "00000 00000 10001 10001 10001 01010 00100"],
      ["w", "00000 00000 10001 10001 10101 10101 01010"], ["x", "00000 00000 10001 01010 00100 01010 10001"],
      ["y", "00000 00000 10001 10001 10001 10001 01111 00001 01110"], ["z", "00000 00000 11111 00010 00100 01000 11111"],
      [".", "00000 00000 00000 00000 00000 01100 01100"], [",", "00000 00000 00000 00000 01100 00100 01000"],
      [":", "00000 01100 01100 00000 01100 01100 00000"], ["/", "00001 00001 00010 00100 01000 10000 10000"],
      ["'", "01100 00100 01000 00000 00000 00000 00000"], ["-", "00000 00000 00000 11111 00000 00000 00000"],
      ["(", "00010 00100 01000 01000 01000 00100 00010"], [")", "01000 00100 00010 00010 00010 00100 01000"],
      ["!", "00100 00100 00100 00100 00100 00000 00100"], ["_", "00000 00000 00000 00000 00000 00000 11111"]
    ];
    for (entry in table)
    {
      var rows:Array<Int> = [];
      for (row in entry[1].split(" "))
      {
        var bits = 0;
        for (i in 0...row.length) bits = (bits << 1) | (row.charAt(i) == "1" ? 1 : 0);
        rows.push(bits);
      }
      glyphs.set(entry[0], rows);
    }
  }
}
