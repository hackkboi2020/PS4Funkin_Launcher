package;

#if cpp
import sys.thread.Thread;

@:cppFileCode("
#include <stdio.h>
#include <string.h>
#include <stdint.h>

static hx::StackContext *gStallContext = 0;
static char *gStallStackLow = 0;
static char *gStallStackHigh = 0;
static char *gStallImageLow = 0;
static char *gStallImageHigh = 0;
static int gStallDepth = 0;
static int gStallBadFrame = 0;
static int gStallBadPosition = 0;
static int gStallBadName = 0;
static const void *gStallFirstFrame = 0;
static const void *gStallFirstPosition = 0;

static bool StallInStack(const void *p)
{
	return (const char *)p >= gStallStackLow && (const char *)p < gStallStackHigh;
}

static bool StallInImage(const void *p)
{
	return (const char *)p >= gStallImageLow && (const char *)p < gStallImageHigh;
}

static void StallCopyName(char *out, int size, const char *name)
{
	int i = 0;
	if (name && StallInImage(name))
	{
		while (i < size - 1 && StallInImage(name + i) && name[i] != 0)
		{
			char c = name[i];
			out[i++] = (c >= 32 && c < 127) ? c : '?';
		}
	}
	out[i] = 0;
}

static ::String StallDiagnostics()
{
	char line[400];
	snprintf(line, sizeof(line), \"depth %d, rejected %d frames (stack %p..%p), %d positions (image %p..%p), %d names; first frame %p, position %p\",
		gStallDepth, gStallBadFrame, (void *)gStallStackLow, (void *)gStallStackHigh, gStallBadPosition, (void *)gStallImageLow,
		(void *)gStallImageHigh, gStallBadName, gStallFirstFrame, gStallFirstPosition);
	return ::String::create(line);
}
")
class StallProfiler
{
  /** Stalls shorter than this are not sampled. */
  static inline var THRESHOLD:Float = 0.5;

  /** Time between two samples of the main thread's stack. */
  static inline var INTERVAL:Float = 0.05;

  /** Frames of each sample kept for the "hottest call paths" list (innermost first). */
  static inline var PATH_FRAMES:Int = 6;

  static var beats:Int = 0;
  static var started:Bool = false;
  static var running:Bool = false;

  /** Call on the main thread once, after the window exists. */
  public static function start(app:lime.app.Application):Void
  {
    if (started) return;
    started = true;

    #if HXCPP_STACK_TRACE
    untyped __cpp__('
      gStallContext = hx::StackContext::getCurrent();
      char stackHere = 0;
      // the main thread stack grows down from here; other thread stacks sit right under it
      gStallStackHigh = &stackHere + 256 * 1024;
      gStallStackLow = &stackHere - 1024 * 1024;
      // StackPosition records live in the program image, loaded at 0x400000
      {
        const uintptr_t here = (uintptr_t)&gStallContext;
        const uintptr_t range = (uintptr_t)768 * 1024 * 1024;
        const uintptr_t imageBase = (uintptr_t)0x400000;
        gStallImageLow = (char *)(here > imageBase + range ? here - range : imageBase);
        gStallImageHigh = (char *)(here + (uintptr_t)16 * 1024 * 1024);
      }
    ');
    app.onUpdate.add(function(_) beats++);
    Thread.create(run);
    GameLog.write("INFO", "stall profiler: sampling the main thread every " + Std.int(INTERVAL * 1000) + " ms during stalls over "
      + Std.int(THRESHOLD * 1000) + " ms");
    #else
    GameLog.write("INFO", "stall profiler: off (built without HXCPP_STACK_TRACE)");
    #end
  }

  #if HXCPP_STACK_TRACE
  static function run():Void
  {
    if (running) return;
    running = true;
    GameLog.write("INFO", "stall profiler: sampling thread running");
    try
    {
      loop();
    }
    catch (e:Dynamic)
    {
      GameLog.write("ERROR", "stall profiler: sampling thread stopped: " + Std.string(e));
    }
  }

  static function loop():Void
  {
    var lastBeat = beats;
    var emptyLogs = 0;
    var stallStart = haxe.Timer.stamp();
    var samples = 0;
    var functions = new Map<String, Int>();
    var paths = new Map<String, Int>();
    var nextNote = 5.0;

    while (true)
    {
      Sys.sleep(INTERVAL);

      var now = haxe.Timer.stamp();
      var beat = beats;
      if (beat != lastBeat)
      {
        if (samples > 0)
        {
          report(now - stallStart, samples, functions, paths);
          samples = 0;
          functions = new Map<String, Int>();
          paths = new Map<String, Int>();
        }
        lastBeat = beat;
        stallStart = now;
        nextNote = 5.0;
        continue;
      }

      var stalled = now - stallStart;
      if (stalled < THRESHOLD) continue;

      var frames = sample();
      if (frames.length == 0)
      {
        if (emptyLogs++ < 3) GameLog.write("WARN", "stall profiler: empty sample after " + Std.int(stalled * 1000) + " ms: " + diagnostics());
        continue;
      }
      samples++;

      // inclusive count: a function counts once per sample even when it is on the stack several times
      var seen = new Map<String, Bool>();
      for (frame in frames)
      {
        var name = functionOf(frame);
        if (seen.exists(name)) continue;
        seen.set(name, true);
        functions.set(name, (functions.exists(name) ? functions.get(name) : 0) + 1);
      }

      var path = frames.slice(0, PATH_FRAMES).join(" < ");
      paths.set(path, (paths.exists(path) ? paths.get(path) : 0) + 1);

      if (stalled >= nextNote)
      {
        nextNote += 5.0;
        GameLog.write("WARN", "stall profiler: main loop busy for " + Std.int(stalled) + " s, now in " + frames.slice(0, 8).join(" < "));
      }
    }
  }

  static function report(seconds:Float, samples:Int, functions:Map<String, Int>, paths:Map<String, Int>):Void
  {
    var lines:Array<String> = [];
    lines.push("stall profiler: main loop was busy for " + (Math.round(seconds * 10) / 10) + " s, " + samples + " samples");

    lines.push("  functions on the stack (share of the stall, inclusive):");
    for (entry in top(functions, 18))
      lines.push("    " + StringTools.lpad(Std.string(Math.round(entry.count * 100 / samples)), " ", 3) + "%  " + entry.key);

    lines.push("  hottest call paths (innermost first):");
    for (entry in top(paths, 6))
      lines.push("    " + StringTools.lpad(Std.string(Math.round(entry.count * 100 / samples)), " ", 3) + "%  " + entry.key);

    for (line in lines)
      GameLog.write("INFO", line);
  }

  static function top(counts:Map<String, Int>, limit:Int):Array<{key:String, count:Int}>
  {
    var list = [for (key => count in counts) {key: key, count: count}];
    list.sort(function(a, b) return b.count - a.count);
    return list.slice(0, limit);
  }

  /** "funkin.play.PlayState.create:1234" -> "funkin.play.PlayState.create" */
  static function functionOf(frame:String):String
  {
    var colon = frame.lastIndexOf(":");
    return colon > 0 ? frame.substr(0, colon) : frame;
  }

  /** Why the last sample found no frames: stack depth, rejected entries and the addresses checked. */
  static function diagnostics():String
  {
    return untyped __cpp__('StallDiagnostics()');
  }

  /** The main thread's Haxe call stack, innermost frame first, as "Class.function:line" entries. */
  static function sample():Array<String>
  {
    var frames:Array<String> = [];
    untyped __cpp__('
      hx::StackContext *ctx = gStallContext;
      int depth = ctx ? ctx->getDepth() : 0;
      gStallDepth = depth;
      gStallBadFrame = 0;
      gStallBadPosition = 0;
      gStallBadName = 0;
      gStallFirstFrame = depth > 0 ? (const void *)ctx->getStackFrame(depth - 1) : 0;
      gStallFirstPosition = 0;
      if (depth > 4096) depth = 0;
      char name[160];
      char entry[200];
      for (int i = depth - 1; i >= 0 && {0}->length < 48; i--)
      {
        hx::StackFrame *frame = ctx->getStackFrame(i);
        if (!frame || !StallInStack(frame)) { gStallBadFrame++; continue; }
        const hx::StackPosition *position = frame->position;
        if (!gStallFirstPosition) gStallFirstPosition = position;
        if (!position || !StallInImage(position)) { gStallBadPosition++; continue; }
        StallCopyName(name, sizeof(name), position->fullName);
        if (!name[0]) { gStallBadName++; continue; }
        int line = 0;
        #ifdef HXCPP_STACK_LINE
        line = frame->lineNumber;
        #endif
        // a frame the main thread left while it was being read: its line is stale, so the entry is dropped
        if (line < 0 || line > 200000) { gStallBadName++; continue; }
        snprintf(entry, sizeof(entry), "%s:%d", name, line);
        {0}->push(::String::create(entry));
      }
    ', frames);
    return frames;
  }
  #end
}
#end
