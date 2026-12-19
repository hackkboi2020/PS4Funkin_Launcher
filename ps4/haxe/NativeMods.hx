package;

import sys.FileSystem;
import sys.io.File;

typedef NativeModEntry =
{
	var dir:String;
	var title:String;
	var version:String;
	var description:String;
	var enabled:Bool;
	var compatible:Bool;
	var api:String;
}

@:cppFileCode("#include <stddef.h>
#include <stdio.h>
#include <string.h>
extern \"C\" int sceUserServiceGetInitialUser(int *);
extern \"C\" int scePadGetHandle(int, int, int);
extern \"C\" int scePadReadState(int, void *);
extern \"C\" int sceKernelLoadStartModule(const char *, size_t, const void *, unsigned int, void *, int *);
extern \"C\" int sceKernelDlsym(int, const char *, void **);
extern \"C\" const char *sceKernelGetFsSandboxRandomWord();
static int funkinNativeRestart()
{
	char path[256];
	int result = 0;
	int handle = -1;
	const char *word = sceKernelGetFsSandboxRandomWord();
	if (word && word[0])
	{
		snprintf(path, sizeof(path), \"/%s/common/lib/libSceSystemService.sprx\", word);
		handle = sceKernelLoadStartModule(path, 0, 0, 0, 0, &result);
	}
	if (handle < 0)
		handle = sceKernelLoadStartModule(\"/system/common/lib/libSceSystemService.sprx\", 0, 0, 0, 0, &result);
	if (handle < 0)
		return handle;
	void *address = 0;
	if (sceKernelDlsym(handle, \"sceSystemServiceLoadExec\", &address) != 0 || !address)
		return -2;
	char *argv[] = {0};
	return ((int (*)(const char *, char *const *))address)(\"/app0/eboot.bin\", argv);
}
static unsigned int funkinNativeButtons()
{
	int user = -1;
	if (sceUserServiceGetInitialUser(&user) != 0)
		return 0;
	int handle = scePadGetHandle(user, 0, 0);
	if (handle < 0)
		return 0;
	unsigned int data[128];
	memset(data, 0, sizeof(data));
	if (scePadReadState(handle, data) != 0)
		return 0;
	return data[0];
}
")
// Mod list and load order.
class NativeMods
{
	public static inline var FILE:String = "/data/FridayNative/native_mods.txt";
	public static inline var ROOT:String = "/data/FridayNative/mods";

	static inline var PAD_L1:Int = 0x0400;
	static inline var PAD_R1:Int = 0x0800;
	static var bootChecked:Bool = false;

	// Folders Polymod should load, in order
	public static function enabledDirs():Array<String>
	{
		createRoot();
		if (!bootChecked)
		{
			bootChecked = true;
			if (safeModeHeld())
				turnAllOff();
		}
		var dirs = [for (entry in entries()) if (entry.enabled && entry.compatible) entry.dir];
		trace('mods: loading ${dirs.length} enabled mod(s): ${dirs.join(", ")}');
		registerFonts(dirs);
		return dirs;
	}

	// Fonts shipped by mods (mods/<mod>/fonts/*.ttf|otf)
	static function registerFonts(dirs:Array<String>):Void
	{
		var count = 0;
		for (dir in dirs)
		{
			var folder = ROOT + "/" + dir + "/fonts";
			try
			{
				if (!FileSystem.exists(folder) || !FileSystem.isDirectory(folder))
					continue;
				for (name in FileSystem.readDirectory(folder))
				{
					var lower = name.toLowerCase();
					if (!StringTools.endsWith(lower, ".ttf") && !StringTools.endsWith(lower, ".otf"))
						continue;
					var path = folder + "/" + name;
					var font = openfl.text.Font.fromFile(path);
					if (font == null)
						continue;
					openfl.text.Font.registerFont(font);
					@:privateAccess ManifestResources.registerFontNames(font, path);
					@:privateAccess ManifestResources.registeredFonts.set("assets/fonts/" + name, font);
					count++;
				}
			}
			catch (e:Dynamic)
			{
				trace('mods: fonts of $dir could not be registered ($e)');
			}
		}
		if (count > 0)
		{
			ManifestResources.refreshFontCache();
			trace('mods: $count mod font(s) registered');
		}
	}

	// Every folder in the mods folder, in load order, with its state
	public static function entries():Array<NativeModEntry>
	{
		var found = new Map<String, NativeModEntry>();
		var names:Array<String> = [];
		try
		{
			if (FileSystem.exists(ROOT))
				names = FileSystem.readDirectory(ROOT);
		}
		catch (e:Dynamic)
		{
			trace('mods: could not list $ROOT ($e)');
		}

		for (name in names)
		{
			if (name.length == 0 || name.charAt(0) == "." || name.charAt(0) == "_")
				continue;
			try
			{
				if (FileSystem.isDirectory(ROOT + "/" + name))
					found.set(name, readEntry(name));
			}
			catch (e:Dynamic)
			{
				trace('mods: $name skipped ($e)');
			}
		}

		var ordered:Array<NativeModEntry> = [];
		for (line in readList())
		{
			var entry = found.get(line.dir);
			if (entry == null)
				continue;
			if (entry.compatible)
				entry.enabled = line.enabled;
			ordered.push(entry);
			found.remove(line.dir);
		}

		// mods seen for the first time: off until the player turns them on
		var rest = [for (entry in found) entry];
		for (entry in rest)
			entry.enabled = false;
		rest.sort(function(a, b) return a.dir < b.dir ? -1 : (a.dir > b.dir ? 1 : 0));
		return ordered.concat(rest);
	}

	// reads _polymod_meta.json, one broken mod doesn't stop the rest
	static function readEntry(dir:String):NativeModEntry
	{
		var entry:NativeModEntry = {dir: dir, title: dir, version: "", description: "", enabled: false, compatible: false, api: ""};
		var path = ROOT + "/" + dir + "/_polymod_meta.json";
		if (!FileSystem.exists(path))
		{
			trace('mods: $dir has no _polymod_meta.json');
			return entry;
		}
		var meta:Dynamic = null;
		try
		{
			meta = haxe.Json.parse(File.getContent(path));
		}
		catch (e:Dynamic)
		{
			trace('mods: $dir has an unreadable _polymod_meta.json ($e)');
			return entry;
		}
		if (meta == null)
			return entry;
		entry.title = text(meta.title, dir);
		entry.description = text(meta.description, "");
		entry.version = text(meta.mod_version, "");
		entry.api = text(meta.api_version, "");
		entry.compatible = apiSupported(entry.api);
		entry.enabled = entry.compatible;
		if (!entry.compatible)
			trace('mods: $dir is for api ${entry.api.length > 0 ? entry.api : "(none)"}, this game needs 0.8.x');
		return entry;
	}

	static function text(value:Dynamic, fallback:String):String
	{
		if (value == null)
			return fallback;
		var result = StringTools.trim(Std.string(value));
		return result.length > 0 ? result : fallback;
	}

	// Same range Polymod checks for this game: >=0.8.0 <0.9.0
	static function apiSupported(api:String):Bool
	{
		var parts = api.split("-")[0].split(".");
		if (parts.length < 2)
			return false;
		var major = Std.parseInt(parts[0]);
		var minor = Std.parseInt(parts[1]);
		return major == 0 && minor == 8;
	}

	public static function save(list:Array<NativeModEntry>):Void
	{
		var text = new StringBuf();
		for (entry in list)
			text.add((entry.enabled || !entry.compatible ? "" : "-") + entry.dir + "\n");
		try
		{
			File.saveContent(FILE, text.toString());
		}
		catch (e:Dynamic)
		{
			trace('mods: could not write $FILE ($e)');
		}
	}

	// Path of the mod's _polymod_icon.png, or null when the mod has none
	public static function iconPath(dir:String):String
	{
		var path = ROOT + "/" + dir + "/_polymod_icon.png";
		try
		{
			return FileSystem.exists(path) ? path : null;
		}
		catch (e:Dynamic)
		{
			return null;
		}
	}

	static function readList():Array<{dir:String, enabled:Bool}>
	{
		var list = [];
		try
		{
			if (!FileSystem.exists(FILE))
				return list;
			for (raw in File.getContent(FILE).split("\n"))
			{
				var line = StringTools.trim(raw);
				if (line.length == 0 || line.charAt(0) == "#")
					continue;
				var off = line.charAt(0) == "-";
				var dir = StringTools.trim(off || line.charAt(0) == "+" ? line.substr(1) : line);
				if (dir.length > 0)
					list.push({dir: dir, enabled: !off});
			}
		}
		catch (e:Dynamic)
		{
			trace('mods: could not read $FILE ($e)');
		}
		return list;
	}

	// L1 + R1 held while the game starts
	static function safeModeHeld():Bool
	{
		var buttons:Int = untyped __cpp__("(int)funkinNativeButtons()");
		return (buttons & PAD_L1) != 0 && (buttons & PAD_R1) != 0;
	}

	public static function turnAllOff():Void
	{
		var list = entries();
		for (entry in list)
			entry.enabled = false;
		save(list);
		trace('mods: safe mode, ${list.length} mod(s) turned off');
	}

	public static function restart():Void
	{
		NativeSettings.save();
		try
		{
			flixel.FlxG.save.flush();
		}
		catch (e:Dynamic) {}
		trace('mods: restarting the game');
		var rc:Int = untyped __cpp__("funkinNativeRestart()");
		trace('mods: restart failed (' + StringTools.hex(rc, 8) + ')');
	}

	static function createRoot():Void
	{
		try
		{
			if (!FileSystem.exists(ROOT))
				FileSystem.createDirectory(ROOT);
		}
		catch (e:Dynamic) {}
	}
}
