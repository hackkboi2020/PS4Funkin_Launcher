package;

import haxe.io.Path;
import lime.utils.AssetLibrary;
import lime.utils.AssetManifest;
import lime.utils.Assets;
import sys.FileSystem;

@:access(lime.utils.Assets)
@:keep
class ManifestResources
{
  public static var preloadLibraries:Array<AssetLibrary>;
  public static var preloadLibraryNames:Array<String>;
  public static var rootPath:String;

  static final LEVEL_LIBRARIES:Array<String> = [
    "songs", "shared", "tutorial", "week1", "week2", "week3", "week4", "week5", "week6", "week7", "weekend1", "sserafim", "videos"
  ];

  static final TEXT_EXTENSIONS:Array<String> = [
    "json", "jsonc", "txt", "xml", "hscript", "hx", "hxs", "hxc", "frag", "vert", "glsl", "csv", "srt", "md", "lua", "ini", "yaml", "yml", "html"
  ];

  static final IMAGE_EXTENSIONS:Array<String> = ["png", "jpg", "jpeg", "gif", "bmp"];
  static final SOUND_EXTENSIONS:Array<String> = ["ogg", "wav", "flac", "opus"];
  static final FONT_EXTENSIONS:Array<String> = ["ttf", "otf"];

  static var fileCount:Int = 0;
  static var videoAliases:Int = 0;
  static var registeredFonts:Map<String, openfl.text.Font> = [];

  public static function refreshFontCache():Void
  {
    var cache = openfl.utils.Assets.cache;
    if (cache == null) return;
    for (id => font in registeredFonts)
    {
      if (!cache.hasFont(id)) cache.setFont(id, font);
    }
  }

  public static function init(config:Dynamic):Void
  {
    preloadLibraries = [];
    preloadLibraryNames = [];

    rootPath = ApplicationMain.DATA_ROOT;
    if (config != null && Reflect.hasField(config, "rootPath"))
    {
      rootPath = Path.addTrailingSlash(Reflect.field(config, "rootPath"));
    }

    var started = haxe.Timer.stamp();
    fileCount = 0;
    var assetsRoot = rootPath + "assets";
    var indexFile = rootPath + "assets_index.txt";

    var paths:Array<String> = [];
    var source = "index";
    if (FileSystem.exists(indexFile))
    {
      for (line in sys.io.File.getContent(indexFile).split("\n"))
      {
        var path = StringTools.trim(line);
        if (StringTools.startsWith(path, "assets/")) paths.push(path);
      }
    }
    if (paths.length == 0)
    {
      source = "folder scan";
      if (FileSystem.exists(assetsRoot) && FileSystem.isDirectory(assetsRoot)) scan(assetsRoot, "assets", paths);
      try
      {
        sys.io.File.saveContent(indexFile, paths.join("\n"));
      }
      catch (e:Dynamic)
      {
        CrashLog.step("funkin: could not write " + indexFile + ": " + Std.string(e));
      }
    }

    var defaultEntries:Array<Dynamic> = [];
    var libraryEntries:Map<String, Array<Dynamic>> = [];
    for (name in LEVEL_LIBRARIES) libraryEntries.set(name, []);
    for (path in paths)
    {
      var rest = path.substr("assets/".length);
      var slash = rest.indexOf("/");
      var first = slash > 0 ? rest.substr(0, slash) : "";
      if (first != "" && libraryEntries.exists(first)) libraryEntries.get(first).push(entry(path, path));
      else defaultEntries.push(entry(path, path));

      // Paths.videos() asks for videos/videos/<name>.mp4: register that id too
      if (first == "videos" && !StringTools.startsWith(rest, "videos/videos/"))
      {
        var alias = "assets/videos/videos/" + rest.substr("videos/".length);
        if (paths.indexOf(alias) < 0)
        {
          libraryEntries.get("videos").push(entry(alias, path));
          videoAliases++;
        }
      }
    }
    if (videoAliases > 0) CrashLog.step("funkin: " + videoAliases + " video ids mapped to assets/videos/videos/");

    register("default", defaultEntries, true);
    for (name in LEVEL_LIBRARIES) register(name, libraryEntries.get(name), true);


    var fonts = 0;
    for (asset in defaultEntries)
    {
      if (asset.type != "FONT") continue;
      try
      {
        var font = openfl.text.Font.fromFile(rootPath + asset.path);
        if (font != null)
        {
          openfl.text.Font.registerFont(font);
          fonts++;
          registerFontNames(font, rootPath + asset.path);
          registeredFonts.set(asset.id, font);
        }
      }
      catch (e:Dynamic)
      {
        CrashLog.step("funkin: font " + asset.path + " could not be registered: " + Std.string(e));
      }
    }

    registerFallbackFonts(rootPath, defaultEntries);
    refreshFontCache();
    CrashLog.step("funkin: " + fileCount + " assets in " + (LEVEL_LIBRARIES.length + 1) + " libraries, " + fonts + " fonts, scanned in "
      + Math.round((haxe.Timer.stamp() - started) * 1000) + " ms (" + source + ") from " + assetsRoot);
  }

  static final FALLBACK_FONT_NAMES:Array<String> = [
    "Courier New", "Courier", "Menlo", "Monaco", "Arial", "Helvetica", "Times New Roman", "_sans", "_serif", "_typewriter"
  ];

  static function registerFallbackFonts(rootPath:String, entries:Array<Dynamic>):Void
  {
    var fallbackPath:String = null;
    for (preferred in ["Inconsolata-Regular.ttf", "vcr.ttf"])
    {
      for (asset in entries)
      {
        if (asset.type == "FONT" && Path.withoutDirectory(asset.path) == preferred)
        {
          fallbackPath = rootPath + asset.path;
          break;
        }
      }
      if (fallbackPath != null) break;
    }
    if (fallbackPath == null)
    {
      CrashLog.step("funkin: no fallback font found, device font names stay unresolved");
      return;
    }

    var registered:Array<openfl.text.Font> = @:privateAccess openfl.text.Font.__registeredFonts;
    var byName:Map<String, openfl.text.Font> = @:privateAccess openfl.text.Font.__fontByName;
    var added:Array<String> = [];
    for (name in FALLBACK_FONT_NAMES)
    {
      var taken = byName.exists(name);
      if (!taken && registered != null)
      {
        for (font in registered)
        {
          if (font != null && font.fontName == name)
          {
            taken = true;
            break;
          }
        }
      }
      if (taken) continue;
      try
      {
        var font = openfl.text.Font.fromFile(fallbackPath);
        if (font == null) continue;
        font.fontName = name;
        openfl.text.Font.registerFont(font);
        byName.set(name, font);
        added.push(name);
      }
      catch (e:Dynamic)
      {
        CrashLog.step("funkin: fallback font " + name + " could not be registered: " + Std.string(e));
      }
    }
    CrashLog.step("funkin: fallback font " + Path.withoutDirectory(fallbackPath) + " registered as " + added.join(", "));
  }

  static function registerFontNames(font:openfl.text.Font, path:String):Void
  {
    var names:Array<String> = [];
    try
    {
      names = readFontNames(sys.io.File.getBytes(path));
    }
    catch (e:Dynamic) {}

    var stem = Path.withoutExtension(Path.withoutDirectory(path));
    if (names.indexOf(stem) < 0) names.push(stem);

    var byName:Map<String, openfl.text.Font> = @:privateAccess openfl.text.Font.__fontByName;
    for (name in names)
    {
      if (name != null && name.length > 0 && !byName.exists(name)) byName.set(name, font);
    }
    font.fontName = names[0];
    CrashLog.step("funkin: font " + Path.withoutDirectory(path) + " registered as " + names.join(", "));
  }

  // family, full name and typographic family from the font "name" table
  static function readFontNames(bytes:haxe.io.Bytes):Array<String>
  {
    inline function u16(p:Int):Int return (bytes.get(p) << 8) | bytes.get(p + 1);
    inline function u32(p:Int):Int return (u16(p) << 16) | u16(p + 2);

    var names:Array<String> = [];
    if (bytes.length < 12) return names;
    var tables = u16(4);
    var nameTable = -1;
    for (i in 0...tables)
    {
      var entry = 12 + i * 16;
      if (entry + 16 > bytes.length) break;
      if (bytes.getString(entry, 4) == "name") nameTable = u32(entry + 8);
    }
    if (nameTable < 0 || nameTable + 6 > bytes.length) return names;

    var count = u16(nameTable + 2);
    var strings = nameTable + u16(nameTable + 4);
    var found:Map<Int, String> = [];
    for (i in 0...count)
    {
      var record = nameTable + 6 + i * 12;
      if (record + 12 > bytes.length) break;
      var platform = u16(record);
      var nameId = u16(record + 6);
      var length = u16(record + 8);
      var start = strings + u16(record + 10);
      if ((nameId != 1 && nameId != 4 && nameId != 16) || start + length > bytes.length) continue;
      if (found.exists(nameId) && platform != 3) continue;

      var text = new StringBuf();
      if (platform == 3 || platform == 0)
      {
        var p = start;
        while (p + 1 < start + length)
        {
          text.addChar(u16(p));
          p += 2;
        }
      }
      else if (platform == 1)
      {
        for (p in start...start + length) text.addChar(bytes.get(p));
      }
      else continue;

      var value = StringTools.trim(text.toString());
      if (value.length > 0) found.set(nameId, value);
    }

    for (id in [4, 1, 16])
    {
      var value = found.get(id);
      if (value != null && names.indexOf(value) < 0) names.push(value);
    }
    return names;
  }

  static function register(name:String, entries:Array<Dynamic>, preload:Bool):Void
  {
    var manifest = new AssetManifest();
    manifest.name = name;
    manifest.rootPath = rootPath;
    manifest.version = 2;
    manifest.libraryArgs = [];
    manifest.libraryType = null;
    manifest.assets = entries;

    var library = AssetLibrary.fromManifest(manifest);
    if (library == null)
    {
      CrashLog.step("funkin: asset library " + name + " could not be created");
      return;
    }

    Assets.registerLibrary(name, library);
    if (preload) preloadLibraries.push(library);
  }

  static function scan(folder:String, prefix:String, paths:Array<String>):Void
  {
    for (name in FileSystem.readDirectory(folder))
    {
      if (name.charAt(0) == ".") continue;
      var full = folder + "/" + name;
      if (FileSystem.isDirectory(full)) scan(full, prefix + "/" + name, paths);
      else paths.push(prefix + "/" + name);
    }
  }

  static function entry(id:String, path:String):Dynamic
  {
    fileCount++;
    return {
      id: id,
      path: path,
      type: typeOf(path)
    };
  }

  static function typeOf(path:String):String
  {
    var extension = Path.extension(path).toLowerCase();
    if (IMAGE_EXTENSIONS.indexOf(extension) >= 0) return "IMAGE";
    if (SOUND_EXTENSIONS.indexOf(extension) >= 0) return path.indexOf("/music/") >= 0 ? "MUSIC" : "SOUND";
    if (FONT_EXTENSIONS.indexOf(extension) >= 0) return "FONT";
    if (TEXT_EXTENSIONS.indexOf(extension) >= 0) return "TEXT";
    return "BINARY";
  }
}
