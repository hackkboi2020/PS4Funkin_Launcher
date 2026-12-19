package funkin.ui.options;

import flixel.FlxCamera;
import flixel.FlxObject;
import flixel.FlxSprite;
import flixel.text.FlxText;
import flixel.util.FlxColor;
import flixel.FlxG;
import flixel.group.FlxSpriteGroup.FlxTypedSpriteGroup;
import funkin.ui.AtlasText.AtlasFont;
import funkin.ui.Page;
import funkin.audio.FunkinSound;
import funkin.graphics.FunkinCamera;
import funkin.graphics.FunkinSprite;
import funkin.ui.TextMenuList.TextMenuItem;
import funkin.ui.options.items.CheckboxPreferenceItem;

// Mods page of the options menu.
class ModsMenu extends Page<OptionsState.OptionsMenuPageName>
{
  static final MAX_TITLE:Int = 24;
  static final MAX_DESC:Int = 90;

  var items:TextMenuList;
  var checkboxes:FlxTypedSpriteGroup<CheckboxPreferenceItem>;
  var descriptions:Array<String> = [];
  var itemDesc:FlxText;
  var itemDescBox:FunkinSprite;
  var menuCamera:FlxCamera;
  var hudCamera:FlxCamera;
  var camFollow:FlxObject;

  var mods:Array<NativeMods.NativeModEntry>;
  var changed:Bool = false;

  public function new()
  {
    super();

    menuCamera = new FunkinCamera('modsMenu');
    FlxG.cameras.add(menuCamera, false);
    menuCamera.bgColor = 0x0;

    hudCamera = new FlxCamera();
    FlxG.cameras.add(hudCamera, false);
    hudCamera.bgColor = 0x0;

    camera = menuCamera;

    add(items = new TextMenuList());
    add(checkboxes = new FlxTypedSpriteGroup<CheckboxPreferenceItem>());

    add(itemDescBox = new FunkinSprite());
    itemDescBox.cameras = [hudCamera];
    itemDescBox.makeSolidColor(1, 1, FlxColor.BLACK);
    itemDescBox.alpha = 0.6;

    add(itemDesc = new FlxText(0, 0, 1180, null, 32));
    itemDesc.cameras = [hudCamera];
    itemDesc.setFormat(Paths.font('vcr.ttf'), 32, FlxColor.WHITE, FlxTextAlign.CENTER, FlxTextBorderStyle.OUTLINE, FlxColor.BLACK);
    itemDesc.borderSize = 3;

    mods = NativeMods.entries();
    createItems();
    showDescription();

    camFollow = new FlxObject(FlxG.width / 2, 0, 140, 70);
    menuCamera.follow(camFollow, null, 0.085);
    var margin = 160;
    menuCamera.deadzone.set(0, margin, menuCamera.width, menuCamera.height - margin * 2);
    menuCamera.minScrollY = 0;

    items.onChange.add(function(selected)
    {
      showDescription();
    });
  }

  function createItems():Void
  {
    for (i in 0...mods.length)
    {
      var index = i;
      var checkbox = new CheckboxPreferenceItem(funkin.ui.FullScreenScaleMode.gameNotchSize.x, 120 * items.length, mods[i].enabled);
      items.createItem(0, (120 * items.length) + 30, titleOf(mods[i]), AtlasFont.BOLD, function()
      {
        toggle(index);
      });
      checkboxes.add(checkbox);
      descriptions.push("");
    }

    if (mods.length == 0)
    {
      items.createItem(0, (120 * items.length) + 30, 'No Mods Found', AtlasFont.BOLD, null, false, false);
      descriptions.push('Copy mod folders to /data/FridayNative/mods.');
    }
    else
    {
      items.createItem(0, (120 * items.length) + 30, 'Turn All Off', AtlasFont.BOLD, turnAllOff);
      descriptions.push('Turns off every mod.');
    }

    items.createItem(0, (120 * items.length) + 30, 'Apply and Restart', AtlasFont.BOLD, NativeMods.restart);
    descriptions.push('Restarts the game with the mods that are on, loading them from top to bottom.');

    refresh();
  }

  function refresh():Void
  {
    for (i in 0...mods.length)
    {
      var mod = mods[i];
      var item:TextMenuItem = items.members[i];
      item.label.text = titleOf(mod);
      item.label.alpha = mod.compatible ? 1 : 0.5;
      var checkbox = checkboxes.members[i];
      checkbox.currentValue = mod.enabled && mod.compatible;
      checkbox.alpha = mod.compatible ? 1 : 0.5;
      descriptions[i] = describe(mod);
    }
  }

  function toggle(index:Int):Void
  {
    var mod = mods[index];
    if (!mod.compatible)
      return;
    mod.enabled = !mod.enabled;
    save();
  }

  function turnAllOff():Void
  {
    for (mod in mods)
      mod.enabled = false;
    save();
  }

  function move(step:Int):Void
  {
    var from = items.selectedIndex;
    var to = from + step;
    if (from >= mods.length || to < 0 || to >= mods.length)
      return;
    var mod = mods[from];
    mods[from] = mods[to];
    mods[to] = mod;
    save();
    items.selectItem(to);
    FunkinSound.playOnce(Paths.sound('scrollMenu'), 0.4);
  }

  function save():Void
  {
    NativeMods.save(mods);
    changed = true;
    refresh();
    showDescription();
  }

  function describe(mod:NativeMods.NativeModEntry):String
  {
    if (!mod.compatible)
      return mod.api.length > 0
        ? 'Made for API ' + mod.api + '. This game runs 0.8.x mods.'
        : 'Missing or unreadable _polymod_meta.json.';
    var text = mod.description.split("\n").join(" ");
    if (text.length > MAX_DESC)
      text = text.substr(0, MAX_DESC - 3) + "...";
    if (mod.version.length > 0)
      text = (text.length > 0 ? text + " " : "") + "(v" + mod.version + ")";
    return text + '\nTriangle / Square: change the load order';
  }

  function titleOf(mod:NativeMods.NativeModEntry):String
  {
    var title = ~/\[[^\]]*\]|\([^)]*\)/g.replace(mod.title, "");
    title = ~/[^A-Za-z0-9 .,'!?&-]/g.replace(title, "");
    title = StringTools.trim(~/ +/g.replace(title, " "));
    if (title.length == 0)
      title = mod.dir;
    if (title.length > MAX_TITLE)
      title = StringTools.trim(title.substr(0, MAX_TITLE - 3)) + "...";
    return title;
  }

  function showDescription():Void
  {
    var text = descriptions[items.selectedIndex];
    if (changed && items.selectedIndex >= mods.length)
      text += '\nChanges apply after a restart.';
    itemDesc.text = text;
    itemDesc.screenCenter();
    itemDesc.y = FlxG.height - itemDesc.height - 40;
    itemDescBox.setPosition(itemDesc.x - 10, itemDesc.y - 10);
    itemDescBox.setGraphicSize(Std.int(itemDesc.width + 20), Std.int(itemDesc.height + 25));
    itemDescBox.updateHitbox();
    itemDesc.visible = itemDescBox.visible = text.length > 0;
  }

  override function update(elapsed:Float):Void
  {
    super.update(elapsed);

    if (items != null) camFollow.y = items.selectedItem.y;

    var pad = FlxG.gamepads.lastActive;
    if (enabled && !items.busy && pad != null)
    {
      if (pad.justPressed.Y) move(-1);
      else if (pad.justPressed.X) move(1);
    }

    items.forEach(function(item:TextMenuItem)
    {
      item.x = (items.selectedItem == item ? 150 : 120) + funkin.ui.FullScreenScaleMode.gameNotchSize.x;
    });
  }

  override function exit():Void
  {
    camFollow.setPosition(640, 30);
    menuCamera.snapToTarget();
    super.exit();
  }
}
