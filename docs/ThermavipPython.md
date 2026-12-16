# The Thermavip Python module

A pure Python plugin can add a processing algorithm, teach Thermavip to open a file format, or add a tool to the main window. The same module can be used interactively from Thermavip's Python console. For instance, opening an image takes two lines once NumPy is imported.

```python
import numpy as np
import Thermavip as th

image = th.open(np.arange(100, dtype=float).reshape(10, 10), name="Detector")
```

This chapter follows a measurement from a file, through a processing, to a player. The [complete GridTools example](#complete-example-gridtools) registers a reader and an image processing, adds two dock widgets, and makes a sample available through the central search bar.

## Install a Python plugin

In the Thermavip Python console, run the following command to find the **user VipPlugins directory** for this installation.

```python
import Thermavip as th
print(th.env_user_plugins_dir())
```

The same location is the **VipPlugins** subdirectory of the folder shown under **Preferences → Environment → Thermavip data folder**. The function already returns the path including `VipPlugins`. Create one directory **directly inside it** for each plugin. For the example in this chapter, the two files are:

```text
VipPlugins/GridTools/__init__.py
VipPlugins/GridTools/sample.tvgrid
```

Extract the companion ZIP into the directory printed above. Check that there is exactly one `GridTools` directory between `VipPlugins` and `__init__.py`. The loader looks for an immediate child directory containing `__init__.py`. Choose a unique, importable Python package name, with the same spelling and case everywhere. A plugin needs neither a compiled library nor a packaging manifest. A larger plugin can put its reader in `devices.py`, its widgets in `widgets.py`, and import them from `__init__.py` with relative imports such as `from .devices import GridReader`.

### How Thermavip loads the package

At startup, a Python-enabled Thermavip imports the package and looks up a module-level **instance** named `<PackageName>_interface`. It calls the instance's `load()` method. With a package named `GridTools`, the smallest entry point is:

```python
from Thermavip.Plugins import VipPluginInterface

class GridToolsPlugin(VipPluginInterface):
    def load(self):
        return self.Success

GridTools_interface = GridToolsPlugin()
```

Put registrations and UI setup in `load()`. Return `self.Success` when initialization is complete, or `self.Failure` for an explicit failure. `self.ExitProcess` is intended for a plugin that has completed a startup task and wants Thermavip to exit. If initialization raises, the loader reports the Python error. Restart Thermavip after installing or editing a package. By default the application scans its plugin directories. Installations using a `Plugins.ini` section or an explicit startup plugin list must include the package name in the active selection.

| Optional interface method | Use |
| --- | --- |
| `description()`, `version()`, `author()`, `link()` | Supply strings describing the plugin. |
| `stylesheet()` | Return Qt stylesheet text for the application. This affects application widgets. Plot items also have their own styling API. |
| `save()`, `restore(state)` | Store plugin state with a session. Return `bytes` from `save()`. The loader passes nonempty saved bytes back to `restore()`. For a few preferences, UTF-8 encoded JSON is sufficient. |
| `unload()` | Release plugin-owned resources during application shutdown. Stop any producer threads and close files or capture devices that the plugin still owns. |

### Which imports to use

| Module | Common entry points |
| --- | --- |
| `Thermavip` | `VipAnyData`, `VipPointVector`, `VipIntervalSampleVector`, `VipPlayer`, `VipWorkspace`, `open()`, logging, search shortcuts and dialogs |
| `Thermavip.Plugins` | `VipPluginInterface` |
| `Thermavip.Processing` | `VipProcessingObject`, port declarations, `VipDisplayHint`, `register_processing()` |
| `Thermavip.IODevice` | `VipIODevice`, `VipTimeRangeBasedGenerator`, `VipFileHandler`, `VipInputDevice`, `VipOutputDevice` |
| `Thermavip.Shape` | `VipShape` and `VipSceneModel` for regions of interest |
| `Thermavip.MainWindow` | `VipMainWindow` for docks, menus and preference pages |
| `Thermavip.Progress` | `VipProgress` for progress and cancellation |

Use a Python-enabled host with NumPy. Widget examples also need `qtpy` and a compatible PyQt or PySide binding for the Qt version used by Thermavip. Import Qt classes through `qtpy` so they use the selected binding. `MainWindow` checks whether the host permits this integration when imported. A numerical algorithm can be exercised separately in Python, while opening players, registering extensions and manipulating the main window require a running Thermavip instance.

## Data exchanged with Thermavip

A processing port carries a `VipAnyData`. The `data` member holds the value, `time` holds a timestamp in **nanoseconds**, and `attributes` holds metadata. The default timestamp is `th.VipInvalidTime`. It is appropriate for a static image or curve. A curve's x coordinates have their own unit and are independent of this timestamp.

| Data to display | Python representation |
| --- | --- |
| Grayscale image or numerical field | A two-dimensional NumPy array indexed as `image[row, column]` |
| Signal | `th.VipPointVector(x, y)` with equal-length coordinate and value sequences. Access them as `.x` and `.y`. |
| Histogram | `th.VipIntervalSampleVector(intervals, values)` with an `(N, 2)` array of bin limits and an `(N,)` array of values |
| Geometry or regions of interest | `VipShape` for one shape or `VipSceneModel` for a collection |
| Named or timestamped value | Wrap any supported payload in `th.VipAnyData(...)`. Use `name`, `x_unit`, `y_unit`, `z_unit` or `stylesheet` for standard metadata. |

```python
x = np.array([0.0, 0.5, 1.0])
measured = th.VipAnyData(th.VipPointVector(x, [18.0, 19.2, 20.1]),
                         name="Measured", x_unit="s", y_unit="°C")
plot = th.open(measured)
target = th.VipAnyData(th.VipPointVector(x, [20, 20, 20]), name="Target")
th.open(target, player=plot)

bins = th.VipIntervalSampleVector([(18, 19), (19, 20), (20, 21)], [2, 5, 3])
histogram = th.open(bins, name="Temperature distribution")
```

`VipAnyData(incoming, data=new_value)` makes a new envelope with the input timestamp and attributes. The attributes dictionary is shared. If a processing changes metadata, first assign `out.attributes = incoming.attributes.copy()` and then change `out.name` or another entry. To set a custom attribute on a fresh value, use `value.attributes["Detector"] = "A"`. Passing `attributes={...}` to the constructor creates a metadata entry named `attributes`.

When reading data back, use the representation of the corresponding bridge direction. For example, a real-valued native point vector returns as a `VipPointVector`. A native histogram returns as a two-element list containing its values and flattened bin limits in this revision. To send that histogram back, reshape the limits to `(-1, 2)` and construct a `VipIntervalSampleVector`.

## Register a processing

Subclass `VipProcessingObject`. Declare ports on the **class** so Thermavip can discover their names. Initialize defaults on the **instance** after calling `super().__init__()`. The host constructs registered classes without arguments. In `apply()`, read current input and property values and assign each result to an output. Raise an exception if the algorithm cannot process the input.

| Declaration | Meaning |
| --- | --- |
| `source = VipInput()` | One incoming value. Read `self.source.data` for its payload. |
| `result = VipOutput()` | One outgoing value. Assign a raw payload or a `VipAnyData` to `self.result`. |
| `gain = VipProperty()` | One processing parameter. Set a default in the constructor and read it through `self.gain.data`. |
| `VipMultiInput()`, `VipMultiOutput()`, `VipMultiProperty()` | A group of ports. The instance exposes a `VipAnyDataList`. Use `resize(n)` to establish the count, then read or assign entries by index. |

For a curve transform, keep the x coordinates and compute new y values. This example expresses the same gain operation as the image processing in the full plugin, but preserves the sampling coordinates of a signal.

```python
from Thermavip.Processing import (
    VipDisplayHint, VipInput, VipOutput, VipProcessingObject, VipProperty,
    register_processing,
)

class CurveGain(VipProcessingObject):
    description = "Scale the values of a signal."
    category = "Signals"
    display_hint = VipDisplayHint.InputTransform
    source = VipInput()
    gain = VipProperty()
    result = VipOutput()

    def __init__(self):
        super().__init__()
        self.gain = 2.0
        self.result = th.VipAnyData()

    def apply(self):
        curve = self.source.data
        if not isinstance(curve, th.VipPointVector):
            raise ValueError("CurveGain expects a real-valued signal")
        scaled = th.VipPointVector(curve.x, curve.y * self.gain.data)
        self.result = th.VipAnyData(self.source, data=scaled)
```

Call `register_processing(CurveGain)` in `load()` to register the **class** with the host. To apply a processing to an item already on screen, pass an **instance** to the player. The processing name identifies this operation in the item's processing list. The item name distinguishes signals in a shared plot.

```python
plot.add_processing(CurveGain(), "Calibration", item_name="Measured")
calibration = plot.get_processing("Calibration", item_name="Measured")
plot.remove_processing("Calibration", item_name="Measured")
```

`InputTransform` describes a transformation that preserves the input type and shape. `DisplayOnSameSupport` describes a result that can share a player's display. `DisplayOnDifferentSupport` indicates that the result belongs in another view. `UnknownDisplayHint` is the default. These hints describe the result to Thermavip. Validate accepted input types in the algorithm itself.

For a stateful filter, implement `reset()` to clear accumulated samples. Implement `copy_parameters(dst)` when a copy needs plugin-specific parameters. A processing can also implement `editor()` to return a Qt widget bound to the instance. Keep the numerical work in `apply()` and the controls in the editor.

## Read, write and stream data

A `VipIODevice` is a processing object that opens a resource. It uses the same port declarations and the same `register_processing(DeviceClass)` call. Set `file_filters` for the file chooser and implement `probe(filename, first_bytes=b"")` to recognize the paths the device can open. Make probing quick. Open or decode the resource in `open(mode)`, where `self.path` is available. The default probe recognizes a path prefixed with the concrete class name and a colon.

| Kind of device | Typical implementation |
| --- | --- |
| Static resource | Inherit `VipIODevice`. The defaults are `Resource` and `ReadOnly`. Load the data and publish the initial output in `open()`. The full example reads an image this way. |
| Temporal reader | Inherit `VipTimeRangeBasedGenerator`. Assign frame timestamps, publish a first frame, and implement `read(time)` to seek and assign the requested frame. |
| Sequential reader | Set `device_type = VipIODevice.Sequential`. Publish a representative first value in `open()`. Start and stop acquisition in `set_streaming_enabled(enable)`. |
| Writer | Declare inputs, set `supported_modes` to the supported write flags, open the destination in `open(mode)`, and consume the current inputs in `apply()`. Release or flush writer resources in `close()`. |
| File action | Inherit `VipFileHandler` and implement `open_file()` to act on `self.path`. The base class handles a read-only open. |

Call `super().open(mode)` after successfully preparing the device. It records `open_mode`, which the native wrapper reads. A reader calling `super().read(time)` must already be open. It validates the mode and records the current time. Use `super().close()` in a custom close method and make cleanup safe to call more than once. The native wrapper closes a device before reopening it. It also reads the initial outputs after `open()`, which helps the application select a player. Set the size of multi-output groups before `open()` returns and keep that size stable during `read()`.

### Temporal and sequential sources

A temporal recording has a known time range. Supply one integer nanosecond timestamp per frame. `VipTimeRangeBasedGenerator.timestamps` sorts the timestamps and sets `size`, so keep the frame data in the same chronological order. In this revision the base `time_to_pos()` can select an incorrect position between frames and can index past the last entry in the final interval. If a reader accepts arbitrary seek times, override it. The following method selects the nearest frame and chooses the earlier frame on a tie.

```python
def time_to_pos(self, time):
    times = self.timestamps
    if len(times) == 0:
        return th.VipInvalidPosition
    i = int(np.searchsorted(times, time, side="left"))
    if i == 0 or i == len(times):
        return min(i, len(times) - 1)
    return i - 1 if time - times[i - 1] <= times[i] - time else i
```

In `read(time)`, use that position to decode the frame and publish `th.VipAnyData(frame, time=self.pos_to_time(position))`. The actual frame timestamp can differ from the requested seek time. If the file contains no frames, report the error in `open()` before attempting to decode the first one.

A sequential source receives samples as they arrive. On an **open** sequential device, assigning `self.image = packet` or `self.images[index] = packet` notifies the host about that output. Mutating a NumPy buffer already held by a port does not trigger the assignment hook. Use one assignment per new sample and give each sample its acquisition time in nanoseconds. An acquisition worker should stop on disable or close. Handle repeated enable and disable requests, release the capture handle after the worker stops, and call the base `set_streaming_enabled(enable)` to record the state.

### Use a reader already available in Thermavip

`VipInputDevice` and `VipOutputDevice` give Python access to a registered native device. Set `path` first. Assigning a new path recreates the native device and refreshes the available ports and properties. Then set device-specific properties, open it and use the indexed ports. For example, with an installed reader and an indexed video file:

```python
from Thermavip.IODevice import VipInputDevice

reader = VipInputDevice()
reader.path = recording_path
reader.open()
try:
    if reader.device_type == reader.Temporal and reader.size > 0:
        reader.read(reader.pos_to_time(0))
        first_frame = reader.outputs[0].data
finally:
    reader.close()
```

For a writer, select the path, configure `inputs` and properties required at open, call `open()`, then assign each new input and call `apply()`. Close it after writing. A player's `sources` property returns non-owning `VipInputDevice` wrappers for devices already used in that player. The player retains ownership of those sources.

## Workspaces, players and regions of interest

A workspace arranges players and controls their common timeline. A player displays data and provides operations on its items. The Python objects are handles to windows in the application. The user can close those windows while the plugin remains loaded.

```python
workspace = th.VipWorkspace.make()       # Create and select a workspace.
workspace.title = "Detector comparison"
raw = th.open(np.zeros((32, 32)), name="Raw")
reference = th.open(np.ones((32, 32)), player=raw, side="right",
                    name="Reference")
workspace.resize()
```

With a compatible existing player, `th.open(value, player=player)` targets its contents. Adding a different named curve to a plot overlays it. Supplying `side="left"`, `"right"`, `"top"` or `"bottom"` places a new player next to the target. An ordinary Qt widget can also occupy a player pane. The return value from `th.open()` is a **`VipPlayer` wrapper** when a player is available. Operations such as loading a session can succeed and return `None`. Supported inputs also include recognized file paths, opened devices, and VTK objects when the installation provides VTK support.

| Task | Python API |
| --- | --- |
| Find the destination | `VipWorkspace()` and `VipPlayer()` refer to the current workspace and focused player. Construction can raise `RuntimeError` when none exists. Use `VipWorkspace.all()`, `workspace.players`, `player.workspace`, or a saved wrapper's `alive` property when navigating. |
| Set the layout | Use `workspace.orientation` with `VipWorkspace.RowMajor` or `ColumnMajor`, `set_row_ratio(row, ratio)` for a row height, and `player.select()` to focus a pane. |
| Control acquisition or playback | `workspace.stream(True)` enables sequential sources. `workspace.play(True)` starts temporal playback. Pass `False` to stop. Use `time_range`, `set_time(ns)` and `closest_time(ns)` to navigate a recording. |
| Inspect a display | `player.item_list()` lists items. `player.get(data_name)` retrieves a value. Plot and image controls include `zoom()`, `set_grid_visible()` and color-map settings where supported. |
| Customize appearance | `player.set_stylesheet(sheet, data_name)` can target a named item. Omitting the name applies the sheet to the plot area. `canvas=0` denotes the top canvas in methods that support stacked plots. |
| Capture a view | `player.as_image()` and `workspace.as_image()` return rendered images. `workspace.as_session()` returns session content. |
| Follow application events | `VipWorkspace.register_on_create(callback, call_now=True)` passes workspace IDs and also visits existing workspaces by default. `VipPlayer.register_on_device_attached(callback)` passes the player ID when a device attaches. Construct a wrapper from the supplied ID. |

### Draw a region of interest

A `VipShape` holds coordinates in the player's coordinate system. One pair makes a point. Several pairs form a polyline. Repeat the first pair at the end to close a polygon. `add_shape()` returns an identifier which the player can use to retrieve, update or remove the region.

```python
from Thermavip.Shape import VipShape, VipSceneModel

roi = VipShape([(2, 2), (10, 2), (10, 8), (2, 8), (2, 2)], group="Detector")
roi_id = raw.add_shape(roi)
region = raw.get_shape(roi_id)

scene = VipSceneModel(attributes={})
scene.add_shape(VipShape([(16, 16)]), group="Reference points")
th.open(scene, player=raw)
```

`VipSceneModel` groups several shapes for display as a collection. `VipShape.ellipse()` creates an ellipse from a bounding rectangle. For a video with a time axis, `player.time_trace([roi_id], statistics="min|max|mean")` can plot the change in ROI statistics over time.

## Extend the main window

`Thermavip.MainWindow.VipMainWindow()` wraps the existing main window. The `widget` property exposes its Qt window. Use `generate_menu` for a signal generation action, `extend_help_menu(callback)` to populate the Help menu when it opens, and `tool_widgets` or `tool_widget(name)` to find docks. Add widgets from GUI initialization or a GUI action.

### Application tools and player-aware tools

Pass an ordinary Qt widget to `add_tool_widget()`. Give the content widget a distinctive window title before adding it. Thermavip copies the title into the dock's title and object name. A non-null window icon also creates a toggle action on the tools toolbar. Keep the returned dock if the plugin needs to show or raise it later.

```python
from qtpy.QtCore import Qt
from qtpy.QtWidgets import QLabel
from Thermavip.MainWindow import VipMainWindow

window = VipMainWindow()
status = QLabel("Waiting for a measurement")
status.setWindowTitle("Acquisition status")
bottom = Qt.DockWidgetArea.BottomDockWidgetArea
dock = window.add_tool_widget(status, area=bottom, allowed_areas=bottom)
```

For a tool that follows the selected player, give the content widget a method named **`focusPlayerChanged(self)`**. Thermavip detects the method and creates a player-aware dock. The callback receives no player argument. Use `th.VipPlayer()` inside it and handle an empty selection. Return `True` when the tool applies, or clear the controls and return `False` to disable them. The complete plugin shows both dock types side by side in its source.

### Commands, options and progress

- **Search command.** `th.register_shortcut("Grid tools / Open sample", show_sample)` adds a named command to the central search bar. Pass the callable itself. The command runs when the user selects it.
- **Preference page.** Pass a Qt widget to `window.add_page_option(widget, category, icon)`. It must define both `updatePage()` to refresh its controls and `applyPage()` to commit their values. The icon path is optional.
- **User input.** `th.user_input("Gain", ("Factor", "float", 2.0, (0.0, 10.0, 0.1)))` returns a list of values, or `None` if canceled. Other field types include integers, choices, file paths and folders.
- **Progress.** Import `VipProgress` from `Thermavip.Progress`. Create it with `range=(0, count)`, `value=0` and optionally `cancelable=True`. Update `value` and `text`, and poll `canceled` in the loop. The plugin decides how to finish or roll back canceled work.
- **Logging and paths.** Use `th.log_info()`, `th.log_warning()` and `th.log_error()` for messages. Use `env_data_dir()`, `env_tmp_dir()`, `env_log_dir()` and `env_user_plugins_dir()` for paths selected by the host.
- **Specialized helpers.** `th.resample()` places multiple signals on shared x coordinates. `th.clicked_point()` retrieves the last clicked curve point. Pulse queries depend on installed domain plugins. For a custom console, `Thermavip.EmbeddedIPython.EmbeddedIPython` provides a QtConsole widget with an in-process kernel and a `shutdown()` method for cleanup.

## Complete example: GridTools

This package reads a plain-text grid and applies a gain of two to its image. The launcher dock opens the bundled sample. A second dock displays the focused player's title. The same action is available by typing **Grid tools / Open sample** in the search bar.

**File 1 — `GridTools/sample.tvgrid`**

```text
1 2 3
4 5 6
7 8 9
```

**File 2 — `GridTools/__init__.py`**

```python
from pathlib import Path

import numpy as np
import Thermavip as th
from Thermavip.IODevice import VipIODevice
from Thermavip.Plugins import VipPluginInterface
from Thermavip.Processing import (
    VipDisplayHint, VipInput, VipOutput, VipProcessingObject,
    VipProperty, register_processing,
)


class GridGain(VipProcessingObject):
    category = "Grid tools"
    description = "Multiply each image value by a gain."
    display_hint = VipDisplayHint.InputTransform
    image = VipInput()
    gain = VipProperty()
    result = VipOutput()

    def __init__(self):
        super().__init__()
        self.gain = 2.0
        self.result = th.VipAnyData()

    def apply(self):
        image = self.image.data
        if not isinstance(image, np.ndarray) or image.ndim != 2:
            raise ValueError("GridGain expects a two-dimensional array")
        self.result = th.VipAnyData(self.image, data=image * self.gain.data)


class GridReader(VipIODevice):
    category = "Grid tools"
    description = "Read a whitespace-separated rectangular grid."
    image = VipOutput()

    def __init__(self):
        super().__init__()
        self.file_filters = "Text grids (*.tvgrid)"
        self.image = th.VipAnyData()

    def probe(self, filename, first_bytes=b""):
        return Path(filename).suffix.lower() == ".tvgrid"

    def open(self, mode):
        if mode != self.ReadOnly:
            raise ValueError("GridReader supports reading only")
        values = np.loadtxt(self.path, dtype=float, ndmin=2)
        if values.size == 0:
            raise ValueError("The grid is empty")
        self.image = th.VipAnyData(values, name=Path(self.path).stem)
        super().open(mode)

    def read(self, time):
        # The resource stays available on its output between reads.
        super().read(time)


def show_sample():
    player = th.open(str(Path(__file__).with_name("sample.tvgrid")))
    if player is not None:
        player.add_processing(GridGain(), "Double grid")


class GridToolsPlugin(VipPluginInterface):
    def load(self):
        from qtpy.QtWidgets import QLabel, QPushButton
        from Thermavip.MainWindow import VipMainWindow

        class FocusLabel(QLabel):
            def focusPlayerChanged(self):
                try:
                    title = th.VipPlayer().title
                except RuntimeError:
                    self.setText("No player selected")
                    return False
                self.setText(title)
                return True

        register_processing(GridGain)
        register_processing(GridReader)
        window = VipMainWindow()

        button = QPushButton("Open sample with gain")
        button.setWindowTitle("Grid tools")
        button.clicked.connect(lambda checked=False: show_sample())
        self.launcher = window.add_tool_widget(button)

        label = FocusLabel("No player selected")
        label.setWindowTitle("Grid tools selection")
        self.inspector = window.add_tool_widget(label)

        th.register_shortcut("Grid tools / Open sample", show_sample)
        return self.Success

    def version(self):
        return "1.0"


GridTools_interface = GridToolsPlugin()
```

### Try it in Thermavip

1. Extract the package into `th.env_user_plugins_dir()` and restart Thermavip. If startup uses an explicit plugin list, include `GridTools`.
2. Run **Grid tools / Open sample** from the central search bar or click **Open sample with gain**. The resulting 3 × 3 image has values from 2 to 18.
3. Focus another player. **Grid tools selection** should display its title. The inspector handles the case where no player has focus.
4. To compare the raw data, open the same `sample.tvgrid` through the application's file-open dialog. The reader alone produces values from 1 to 9. The launcher explicitly adds the gain stage. Automatic color scaling can make both images look alike, so compare their pixel values.

If the command is missing, check the package location, the exact spelling of `GridTools_interface`, the active plugin list, and the startup log for an import error. If the plugin loads but a custom file fails to open, test the reader separately: assign `path`, call `open(reader.ReadOnly)`, and inspect the first output's `.data`. This distinguishes a file or decoder problem from player creation.

## How the supplied WTest example fits together

| WTest component | What it demonstrates |
| --- | --- |
| `WTest_interface = TestPlugin()` | Connects the package directory to the loader. Its `load()` registers three classes. Its `save()` and `restore()` exchange bytes. |
| `TestProcessing` | Declares multi-input, multi-output and multi-property ports. It sizes the groups during initialization and applies successive gain factors. For an independent output envelope, use the copy pattern in `CurveGain`. |
| `TestDevice` | Uses OpenCV to seek in an MP4 file. Timestamps map requested times to frame indices. When adapting it, keep fractional frame rates, check that the capture opened and the frame read succeeded, and release the capture in `close()`. OpenCV normally supplies BGR frames. Convert to RGB when the destination expects RGB. |
| `TestStreamingDevice` | Presents frames sequentially from a worker thread and assigns each frame a current timestamp. The temporal reader and this source provide different playback behavior for the same file format. |
| Label, checkbox and preference page | The label is an ordinary dock. The checkbox implements `focusPlayerChanged()` and becomes a player-aware dock. A separate instance supplies the options page. |
| Startup demonstration | Registers a search command, extends Help, opens curves, attaches a processing and adds ROIs. Its WEST path and local MP4 path are installation-specific. It also unregisters `VipMPEGLoader`, deliberately changing normal MP4 handling for the running application. GridTools uses a dedicated extension so it can coexist with existing readers. |

## Source guide

This chapter describes the `audit-remediation` source at revision `81363ac`. The loader and native bridge are included below because they determine discovery, callback arguments and conversions at the Python boundary.

| Topic | Source |
| --- | --- |
| Module API, submodules and docstrings | [Python Thermavip package][package] |
| Plugin entry point and startup selection | [Plugin loader][loader] · [Application startup][startup] |
| Registration, device lifecycle and port transfer | [Python processing bridge][processing] |
| Conversion of curves, histograms, images and metadata | [Python data bridge][conversion] |
| Opening data, player operations, docks and preference pages | [GUI bridge][gui] · [Widget callbacks][callbacks] |

[package]: https://github.com/IRFM/thermavip/tree/81363ac72cadec92c0add1f09353d75887a8c958/src/Python/Thermavip
[loader]: https://github.com/IRFM/thermavip/blob/81363ac72cadec92c0add1f09353d75887a8c958/src/Core/VipPlugin.cpp
[startup]: https://github.com/IRFM/thermavip/blob/81363ac72cadec92c0add1f09353d75887a8c958/src/Thermavip/main.cpp
[processing]: https://github.com/IRFM/thermavip/blob/81363ac72cadec92c0add1f09353d75887a8c958/src/Core/VipPyProcessing.cpp
[conversion]: https://github.com/IRFM/thermavip/blob/81363ac72cadec92c0add1f09353d75887a8c958/src/Core/VipPyOperation.cpp
[gui]: https://github.com/IRFM/thermavip/blob/81363ac72cadec92c0add1f09353d75887a8c958/src/Gui/VipPyThermavipModule.cpp
[callbacks]: https://github.com/IRFM/thermavip/blob/81363ac72cadec92c0add1f09353d75887a8c958/src/Gui/VipPythonManager.cpp
