package;

import sys.FileSystem;
import sys.io.File;

// Settings in native_settings.txt.
class NativeSettings
{
	public static inline var FILE:String = "/data/FridayNative/native_settings.txt";
	public static inline var INPUT_FILE:String = "/data/FridayNative/input_config.txt";
	public static inline var GPU_FILE:String = "/data/FridayNative/gpu_config.txt";

	static inline var DEFAULT_GPU_CONFIG:String = "gnm_video_pool = 2048M\n";

	// performance panel mode
	public static inline var STATS_OFF:Int = 0;
	public static inline var STATS_FPS:Int = 1;
	public static inline var STATS_FULL:Int = 2;
	public static var statsMode:Int = STATS_OFF;

	// Game volume set from the menu, 0 to 100
	public static var volume:Int = -1;

	// USB keyboard and mouse, off by default
	public static var keyboard:Bool = false;
	public static var mouse:Bool = false;

	// extra controller buttons, read live by the backend (OrbisInput.cpp)
	public static final NOTE_KEYS:Array<String> = ["off", "left", "down", "up", "right"];
	public static final SPACE_BUTTONS:Array<String> = ["off", "l1", "r1", "l2", "r2", "l3", "r3", "touchpad"];
	public static var l2Note:String = "off";
	public static var r2Note:String = "off";
	public static var spaceButton:String = "off";

	// values at boot
	public static var bootKeyboard(default, null):Bool = false;
	public static var bootMouse(default, null):Bool = false;

	static var loaded:Bool = false;

	public static function load():Void
	{
		if (loaded)
			return;
		loaded = true;

		// read by the backend at startup: applies next boot
		try
		{
			if (!FileSystem.exists(GPU_FILE))
			{
				File.saveContent(GPU_FILE, DEFAULT_GPU_CONFIG);
				trace('settings: $GPU_FILE was missing, created it with a 2048M video pool (applies after a restart)');
			}
		}
		catch (e:Dynamic)
		{
			trace('settings: could not create $GPU_FILE ($e)');
		}

		for (pair in readPairs(FILE))
		{
			if (pair.key == "stats_panel")
				statsMode = pair.value == "fps" ? STATS_FPS : (pair.value == "full" ? STATS_FULL : STATS_OFF);
			else if (pair.key == "show_stats" && pair.value == "1") // old key
				statsMode = STATS_FULL;
			else if (pair.key == "volume")
			{
				var value = Std.parseInt(pair.value);
				if (value != null)
					volume = value < 0 ? -1 : (value > 100 ? 100 : value);
			}
		}

		for (pair in readPairs(INPUT_FILE))
		{
			if (pair.key == "keyboard")
				keyboard = pair.value != "0";
			else if (pair.key == "mouse")
				mouse = pair.value != "0";
			else if (pair.key == "l2" && NOTE_KEYS.indexOf(pair.value) >= 0)
				l2Note = pair.value;
			else if (pair.key == "r2" && NOTE_KEYS.indexOf(pair.value) >= 0)
				r2Note = pair.value;
			else if (pair.key == "space" && SPACE_BUTTONS.indexOf(pair.value) >= 0)
				spaceButton = pair.value;
		}

		bootKeyboard = keyboard;
		bootMouse = mouse;
		trace('settings: stats ${statsName(statsMode)}, volume ${volume < 0 ? "game" : volume + "%"}, keyboard ${onOff(keyboard)}, mouse ${onOff(mouse)}, l2 $l2Note, r2 $r2Note, space $spaceButton');
	}

	public static function save():Void
	{
		write(FILE, "stats_panel=" + statsName(statsMode) + "\n"
			+ "volume=" + volume + "\n");
		write(INPUT_FILE, "keyboard=" + bit(keyboard) + "\nmouse=" + bit(mouse) + "\nl2=" + l2Note + "\nr2=" + r2Note
			+ "\nspace=" + spaceButton + "\n");
	}

	// True when a setting changed that only applies after a restart
	public static function restartPending():Bool
	{
		return keyboard != bootKeyboard || mouse != bootMouse;
	}

	static function readPairs(path:String):Array<{key:String, value:String}>
	{
		var pairs = [];
		try
		{
			if (!FileSystem.exists(path))
				return pairs;
			for (raw in File.getContent(path).split("\n"))
			{
				var line = StringTools.trim(raw);
				if (line.length == 0 || line.charAt(0) == "#")
					continue;
				var equals = line.indexOf("=");
				if (equals <= 0)
					continue;
				pairs.push({key: StringTools.trim(line.substr(0, equals)), value: StringTools.trim(line.substr(equals + 1))});
			}
		}
		catch (e:Dynamic)
		{
			trace('settings: could not read $path ($e)');
		}
		return pairs;
	}

	static function write(path:String, text:String):Void
	{
		try
		{
			File.saveContent(path, text);
		}
		catch (e:Dynamic)
		{
			trace('settings: could not write $path ($e)');
		}
	}

	public static function statsName(mode:Int):String
	{
		return switch (mode)
		{
			case NativeSettings.STATS_FPS: "fps";
			case NativeSettings.STATS_FULL: "full";
			default: "off";
		};
	}

	// master volume, set on the audio mixer
	public static function applyVolume():Void
	{
		if (volume < 0)
			return;
		try
		{
			lime.media.openal.AL.listenerf(lime.media.openal.AL.GAIN, volume / 100);
			trace('settings: volume $volume%');
		}
		catch (e:Dynamic)
		{
			trace('settings: could not set the volume ($e)');
		}
	}

	static inline function bit(value:Bool):String
		return value ? "1" : "0";

	static inline function onOff(value:Bool):String
		return value ? "on" : "off";
}
