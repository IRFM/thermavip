# Gui library

The *Gui* library defines the Thermavip main window, its workspaces and its players. A plugin uses this library to open data in the application, add controls to an existing player, or provide a tool of its own. A plugin can also teach Thermavip how to display a new data type or how to find a resource from the search bar.

The distinction between the data, the player and the workspace is useful throughout this chapter. For example, a device produces a temperature signal. A display object receives the samples and updates a curve. A plot player shows the curve and provides its axes and tools. The workspace arranges the player next to other players and provides the processing pool and playback controls they share.

## Thermavip main interface

The figure from the original guide shows Thermavip with the WEST plugins and the dark skin. The numbered parts identify the application widgets. The available tools and players depend on the loaded plugins.

![Annotated Thermavip main window showing the application toolbars, docks, workspace tabs, playback controls and players](../../../docs/images/main_interface_annotated.png)

| Figure | Widget | Access or purpose |
| --- | --- | --- |
| 1 | `VipMainWindow` | `vipGetMainWindow()` returns the application window. |
| 2 | `VipIconBar` | `iconBar()` displays the application icon, title and update progress. |
| 3 | File toolbar | `fileToolBar()` provides actions for opening data. |
| 4 | Tools toolbar | `toolsToolBar()` holds actions that show or hide dock widgets. |
| 5 | `VipCloseBar` | `closeBar()` holds window controls and application actions. |
| 6 | Dock widgets | A `VipToolWidget` can sit beside the workspace, share a tab group, or float in its own window. |
| 7 | `VipDisplayArea` | `displayArea()` manages the application's workspaces. |
| 8 | Workspace tabs | `displayArea()->displayTabWidget()->displayTabBar()` provides the tab bar. |
| 9 | `VipPlayWidget` | The playback controls navigate the time range of the workspace. |
| 10 | `VipDisplayPlayerArea` | One workspace, with its own processing pool and player layout. |
| 11 | Players | The figure shows images in `VipVideoPlayer` and signals in `VipPlotPlayer`. |

### Access the main window

`VipMainWindow` inherits `QMainWindow`. Include `VipDisplayArea.h` to use it. The first call to `vipGetMainWindow()` creates the window if necessary. In a GUI plugin, call it from the GUI thread during plugin initialization or from a GUI action.

Choose an entry point according to what the plugin already has.

| Starting point | Entry point | Result |
| --- | --- | --- |
| File names | `window->openPaths(QStringList{fileName})` | Uses the application's normal opening procedure and returns the resulting players. |
| Paths with a specific destination | `window->openPaths(paths, player, workspace)` | Takes a `VipPathList`. Pass a compatible player to request insertion there, or `nullptr` to request new players. |
| Devices already open for reading | `window->openDevices(devices, player, workspace)` | Creates the displays for these devices and opens them in the interface. |
| Newly created players | `window->openPlayers(players, workspace)` | Places the players using the application's layout rules. With no workspace argument, it uses the current workspace or creates one. |
| A search action in a menu or toolbar | `window->focusToSearchLine()` | Moves keyboard focus to the application's search field. |

For a plugin that opens a supported file, `openPaths()` is usually the whole operation. The lower-level factories described below are useful when the plugin already has data in memory, wants to connect a processing output, or needs to choose the exact layout.

## Workspaces

`VipDisplayArea` is the collection of workspaces. `VipDisplayPlayerArea` is a single workspace. These names are close enough that it is worth keeping both variables explicit.

```cpp
#include "VipDisplayArea.h"

auto* window = vipGetMainWindow();
auto* displayArea = window->displayArea();
auto* workspace = new VipDisplayPlayerArea();
workspace->setWindowTitle(QObject::tr("Temperature measurements"));
displayArea->addWidget(workspace);
```

`addWidget()` inserts the workspace as a tab and selects it. To use the user's current workspace, call `currentDisplayPlayerArea()` and check for a null pointer. Use `count()` and `displayPlayerArea(index)` to visit existing workspaces. Use `setCurrentDisplayPlayerArea(workspace)` to select one. A tool acting on a particular player can ask the player for its own `parentDisplayArea()`. This is especially helpful if the user has switched tabs since the tool opened.

A workspace brings together three objects that plugins frequently use.

| Accessor on `VipDisplayPlayerArea` | Role |
| --- | --- |
| `processingPool()` | Owns and coordinates the workspace's processing graph. A device whose data the workspace plays must belong to this pool. |
| `playWidget()` | Controls the pool's temporal devices. Seeking or stepping through frames acts on the workspace timeline. |
| `mainDragWidget()` | Returns the main `VipMultiDragWidget`, creating it if needed. Use `mainDragWidget(nullptr, false)` to inspect a workspace without creating a layout. |

A resource such as a stored curve can share a workspace with a temporal device. It contributes a display, even though it has no sequence of frames to seek through. A sequential device supplies data as it arrives. `VipDisplayArea::streamingButtonEnabled()` checks the current workspace for a sequential device. A plugin providing a reader or processing object can therefore use Thermavip's existing controls by putting the device in the correct pool.

Workspace-wide settings include `setMaxColumns()` for automatic placement and `setUseGlobalColorMap()` to share a color map between video players. `setSupportedOperation()` controls whether the user can close or float the workspace. Apply these settings to the workspace the plugin is responsible for.

To follow navigation, connect to `VipDisplayArea::currentDisplayPlayerAreaChanged`. To follow the focused pane, use `focusWidgetChanged`, whose argument is a `VipDragWidget*` and can be null. `displayPlayerAreaAdded` and `displayPlayerAreaRemoved` track membership. For a customization that applies to *every* workspace, `VipDisplayPlayerArea::addCustomizeFunction()` registers a callback for new workspaces and, by default, calls it on existing ones. Pass `false` as its second argument to affect only future workspaces.

### Arrange players with VipMultiDragWidget

The workspace uses splitters so the user can change the relative size of adjacent players. A `VipMultiDragWidget` has a main splitter, a secondary splitter for each main position, and a tab widget in each cell. With a vertical main splitter, the first index is the row and the second is the column. Each row has its own column count. Tabs in a cell let the user switch between players that occupy the same space.

A `VipDragWidget` wraps one widget and supplies its movable pane. A `VipMultiDragWidget` can itself occupy a cell when a nested layout is needed. The user can drag panes, rearrange them, or drop compatible data on a player. A plugin rarely needs to create the underlying Qt splitters or tab widgets.

The following code fills a new workspace from left to right with a maximum of two players per row. The argument contains newly created players. The loop grows a row or column immediately before filling it.

```cpp
#include "VipDisplayArea.h"
#include "VipDragWidget.h"
#include "VipPlayer.h"

void arrangeInTwoColumns(VipDisplayPlayerArea* workspace,
                         const QList<VipAbstractPlayer*>& players)
{
    auto* layout = workspace->mainDragWidget();
    layout->setOrientation(Qt::Vertical);
    for (int i = 0; i < players.size(); ++i) {
        const int row = i / 2;
        const int column = i % 2;
        if (column == 0)
            layout->mainResize(row + 1);
        layout->subResize(row, column + 1);
        layout->setWidget(row, column, players.at(i));
    }
}
```

`setWidget(row, column, player)` creates a drag wrapper for an ordinary player. **Calling it again at the same position adds a tab.** To display another player alongside the first one, grow the splitter and use the new position. The example assumes a fresh layout. On a populated layout, inspect `mainCount()`, `subCount(row)` and `tabWidget(row, column)` before choosing a destination. Resizing an existing splitter to a smaller count changes the existing layout.

Use `widget(row, column, tabIndex)` to retrieve a drag container. For a single `VipDragWidget`, its own `widget()` returns the contained widget. `indexOf(drag, &tabIndex)` performs the reverse lookup and returns a `QPoint` with the column in `x()` and row in `y()`. `swapWidgets()` exchanges two panes. `vipCreateFromWidgets()` is convenient when a plugin already holds a list of widgets and needs one drag container for the group.

## Players and display objects

A player is the widget with which the user interacts. A display object is the processing object that receives data for a display. For example, one `VipPlotPlayer` can contain several `VipDisplayCurve` objects. Each display updates its own plot item. Adding a second curve to the same player lets both traces use the same plotting controls.

| Player | Typical use in a plugin |
| --- | --- |
| `VipPlotPlayer` | Signals, curves and histograms. Use `viewer()` to access the plotting widget and `toolBar()` to add a plot-specific action. |
| `VipVideoPlayer` | Images, video frames and spectrograms. Its `viewer()` gives access to the image widget. |
| `VipVTKPlayer` | VTK scenes and 3D objects in builds with VTK support. |
| `VipWidgetPlayer` | Places an ordinary `QWidget` inside the player layout. Useful for a table, status view or plugin-specific form. |
| `VipAbstractPlayer` | Common interface for discovering displays, accessing the pool and implementing a new player type. `VipPlayer2D` provides a shared base for the standard plot and video players. |

### Display a signal from a plugin

Use `vipCreatePlayersFromData()` when a plugin has a value ready to show. Use `vipCreatePlayersFromProcessing()` when it already has a device or processing object. The latter establishes a connection to its output, so later samples can reach the same display. Both functions return a list because different outputs may require different players.

This example creates a resource for one signal, places it in the chosen workspace's pool, and opens the generated player there. The resource publishes a `VipPointVector`. Its attributes supply the signal name and axis units.

```cpp
#include "VipDisplayArea.h"
#include "VipGui.h"
#include "VipIODevice.h"
#include "VipVectors.h"

bool showTemperature(VipDisplayPlayerArea* workspace)
{
    if (!workspace)
        return false;

    VipPointVector samples;
    samples.append(VipPoint(0.0, 19.5));
    samples.append(VipPoint(1.0, 20.1));
    samples.append(VipPoint(2.0, 20.3));

    auto* source = new VipAnyResource(workspace->processingPool());
    source->setAttribute("Name", "Temperature");
    source->setAttribute("XUnit", "s");
    source->setAttribute("YUnit", "°C");
    source->setData(QVariant::fromValue(samples));

    const auto players = vipCreatePlayersFromProcessing(source, nullptr);
    if (players.isEmpty()) {
        delete source;
        return false;
    }
    return vipGetMainWindow()->openPlayers(players, workspace);
}
```

Passing `nullptr` for the target player asks the factory to create suitable players. To overlay a second compatible signal, pass the existing plot player to `vipCreatePlayersFromProcessing(secondSource, plotPlayer)`. On success, the existing player is already on screen. Check for an empty result before using `first()`. If subsequent code needs plot-specific methods, use `qobject_cast<VipPlotPlayer*>()` and check the result.

The optional `VipOutput*` argument selects one output of a processing object. With several outputs, the default factory tries to group compatible displays. The optional `QObject* target` gives finer context for a drop, often the plot item under the cursor. The final optional argument is a list to receive display objects. These arguments are useful when a plugin implements a drop operation or needs to customize a newly created display.

### Implement a player

For an ordinary widget, `new VipWidgetPlayer(myWidget)` is enough to participate in the workspace layout. For a player that represents processing outputs, derive from the closest suitable player class. A direct subclass of `VipAbstractPlayer` implements two functions.

- `createEmpty() const` returns a new, empty instance of the player type.
- `displayObjects() const` returns the display objects currently represented by this player. Code that inspects or locates a display depends on this list.

Override `mainDisplayObject()` when one display has a primary role. If overriding `setProcessingPool()`, call the base implementation first so the player's pool association stays valid. For a fixed title, call `setAutomaticWindowTitle(false)` before `setWindowTitle()`. Otherwise the displayed data can supply the title. In a derived player's destructor, call the protected `aboutToDestroy()` at the beginning, while the displays still exist. It stops playback and disables displays during teardown.

Given a plot item or a display object, `VipAbstractPlayer::findAbstractPlayer()` locates its player. Given an upstream processing object, `findOutputPlayers()` finds players showing its outputs. These functions are useful when a plugin action starts from a selected curve or pipeline node.

## Function dispatchers

A function dispatcher lets a plugin register behavior for particular argument types. Thermavip calls the handler when it reaches the corresponding operation. For example, a callback registered for `VipPlotPlayer*` can add a button to plots opened by another plugin or by the user. There is no need to derive a new plot player for this purpose.

### Add an action to plot players

Register the following handler once from the plugin's `load()` function. The property belongs to the player. It prevents creation of a second button if the customization is invoked again, as can happen when restoring a session.

```cpp
#include "VipPlayer.h"
#include <QAction>
#include <QMessageBox>
#include <QToolBar>

static void addSignalInfo(VipPlotPlayer* player)
{
    if (player->property("SensorTools.hasSignalInfo").toBool())
        return;

    player->setProperty("SensorTools.hasSignalInfo", true);
    auto* action = player->toolBar()->addAction(QObject::tr("Signal information"));
    QObject::connect(action, &QAction::triggered, player, [player] {
        QMessageBox::information(player, QObject::tr("Signal information"),
                                 player->windowTitle());
    });
}

static void registerPlotAction()
{
    vipFDPlayerCreated().append<void(VipPlotPlayer*)>(addSignalInfo);
}
```

`vipFDPlayerCreated()` is a notification. The standard 2D player initialization calls all matching handlers. The player argument also acts as the Qt connection context in this example, so the connection follows the player's lifetime.

### Choose a dispatcher

| Dispatcher | When to register a handler |
| --- | --- |
| `vipFDCreateDisplayFromData()` | A new payload type needs a display object that can represent it. The callback receives the payload, the proposed player and the full `VipAnyData`. |
| `vipFDCreatePlayersFromData()` | The payload needs a custom player or special insertion logic. The callback also receives the drop target and returns a list of players. |
| `vipFDCreatePlayersFromProcessing()` | The processing object itself determines the type of player. The callback receives the processing object, proposed player, selected output and drop target. |
| `vipFDCreateWidgetFromIODevice()` | Opening a particular device should produce a custom drag widget. The input is an opened device and the result is a `VipBaseDragWidget*`. |
| `vipFDObjectEditor()` | A particular object type needs its own editor widget. This is useful for plugin processing objects with custom settings. |
| `vipFDPlayerCreated()` | A standard player needs an extra tool or connection after creation. |
| `vipFDAboutToRender()` | A widget needs preparation before rendering. |
| `vipFDShapeStatistics()` | A plugin supplies statistics for shapes selected in a 2D player. |

The factory functions and dispatchers have deliberately similar names. Call `vipCreatePlayersFromData()` to display a value. Call `vipFDCreatePlayersFromData().append<Signature>(handler)` to change how the application displays values of a particular type.

Matching depends on the caller. The two data factories use an exact match on the payload and proposed player, then invoke the last matching registration. The processing factory uses `match()` on the processing object and proposed player. For these factories, returning an empty result from a selected handler can end the operation. Register a narrow signature, handle a null proposed player when creating a view, and handle an existing player when insertion is supported. The VTK implementation illustrates the distinction by registering handlers for the same `VipVTKObject` payload with both `VipAbstractPlayer*` and `VipVTKPlayer*` arguments.

Other player hooks use an uppercase initial letter in their API names. For example, `VipFDItemSelected()` concerns item selection, `VipFDItemRightClick()` concerns the item context menu, and `VipFDDropOnPlotItem()` concerns a drop on an item. Use the spelling and callback signature from `VipPlayer.h` when registering one of these hooks.

## Dock widgets

Use a dock when a tool should remain available as the user changes workspaces. A `VipToolWidget` suits an application-wide tool, such as a device browser or a console. A `VipToolWidgetPlayer` suits an inspector or editor whose contents depend on the focused player. Both use `setWidget()` to install the tool's contents.

### Follow the focused player

The following inspector accepts plot players. Its `setPlayer()` implementation clears the label when focus moves to an image, another widget, or an empty workspace. The return value tells the base class whether the contents apply to this selection.

```cpp
#include "VipDisplayArea.h"
#include "VipPlayer.h"
#include "VipToolWidget.h"
#include <QLabel>
#include <QToolBar>

class SignalInspector : public VipToolWidgetPlayer
{
public:
    explicit SignalInspector(VipMainWindow* window)
        : VipToolWidgetPlayer(window), label(new QLabel)
    {
        setObjectName("SensorTools.SignalInspector");
        setWindowTitle(tr("Signal inspector"));
        label->setTextFormat(Qt::PlainText);
        setWidget(label);
    }

    bool setPlayer(VipAbstractPlayer* player) override
    {
        auto* plot = qobject_cast<VipPlotPlayer*>(player);
        if (!plot) {
            label->clear();
            return false;
        }
        label->setText(tr("Displays in this plot: %1")
                       .arg(plot->displayObjects().size()));
        return true;
    }

private:
    QLabel* label;
};

static SignalInspector* installInspector(VipMainWindow* window)
{
    auto* inspector = new SignalInspector(window);
    window->addDockWidget(Qt::LeftDockWidgetArea, inspector);
    auto* action = window->toolsToolBar()->addAction(inspector->windowTitle());
    inspector->setAction(action);
    return inspector;
}
```

`addDockWidget()` places the dock in the window. `setAction()` associates it with the toolbar action so that the button follows the visibility of the dock. Set a stable, plugin-specific `objectName` for identification. Call `setFloating(true)` if the tool should initially open as a floating window.

`VipToolWidgetPlayer` already follows the workspace focus and calls `setPlayer()` again when the dock is shown. `currentPlayer()` gives access to the tracked player. Automatic title management can append the selected player's title to the dock title. Disable it with `setAutomaticTitleManagement(false)` when the tool needs a fixed caption.

The example updates its count on focus or show. A live inspector that also reacts to changes *within* the selected player should connect to that player's signals and disconnect the previous player's connections on reassignment. This also keeps repeated calls to `setPlayer()` from installing the same connection twice.

## Central search bar

The main window contains a `VipSearchLineEdit` on its upper toolbar. The user can type part of a path or command, choose a suggestion and open it. The field also offers a history of recognized entries. Plugins extend the existing search field by registering a command or a helper. They can focus it through `vipGetMainWindow()->focusToSearchLine()`.

### Add one command

For a fixed action such as “Open signal inspector”, register a shortcut. The built-in `VipShortcutsHelper` suggests labels containing the user's text, ignoring case. Selecting the complete label runs its callback. The registration function is spelled **`registerShorcut`** in this version of the SDK. Registering the same label again replaces its callback.

```cpp
#include "VipSearchLineEdit.h"
#include <QPointer>

// Inside the GUI plugin's load() function
QPointer<SignalInspector> inspector = installInspector(vipGetMainWindow());
VipShortcutsHelper::registerShorcut(QObject::tr("Sensor tools / Open inspector"),
                                   [inspector] {
    if (inspector) {
        inspector->show();
        inspector->raise();
    }
});
```

The guarded pointer becomes null if the dock is destroyed. The shortcut registry retains the callback beyond the scope of `load()`.

### Add a searchable family of resources

Derive from `VipDeviceOpenHelper` when users need completion, such as a list of channels, shots or named datasets. The helper connects a **format**, the text shown to the user, with a **valid path**, the identifier used to open the resource. Implement both directions so a saved identifier can be shown again in a readable form.

| Function | Responsibility |
| --- | --- |
| `format(user_input)` | Return the suggestions that match the partial input. Suggestions can include intermediate choices. |
| `validPathFromFormat(format)` | Recognize a completed entry and return its identifier. Return an empty string for unrelated or incomplete entries. |
| `formatFromValidPath(path)` | Convert a recognized identifier back to its display text. Return an empty string for unknown identifiers. |
| `directOpen(format)` | Return true for a completed suggestion that can open immediately. Returning false lets selection fill in text for further refinement. |
| `open(valid_path)` | The default implementation delegates to `VipMainWindow::openPaths()`. Override this for a virtual resource or a custom action. |
| `cleanFormat(format)` | Optionally normalize a suggestion before putting it back into the field. The default keeps it unchanged. |

Here is a minimal helper for a named signal. It uses the `showTemperature()` function from the player example. Typing “temp” suggests a human-readable label. Opening it creates the signal in the current workspace. The virtual path is stable even if the displayed label is translated.

```cpp
#include "VipDisplayArea.h"
#include "VipSearchLineEdit.h"

class TemperatureSearch : public VipDeviceOpenHelper
{
    static QString label() { return QObject::tr("Sensor demo / Temperature"); }
    static QString path() { return QStringLiteral("sensor-demo:temperature"); }

public:
    QStringList format(const QString& input) const override
    {
        if (!input.isEmpty() && label().contains(input, Qt::CaseInsensitive))
            return {label()};
        return {};
    }

    QString validPathFromFormat(const QString& text) const override
    {
        return text == label() ? path() : QString();
    }

    QString formatFromValidPath(const QString& id) const override
    {
        return id == path() ? label() : QString();
    }

    bool directOpen(const QString& text) const override
    {
        return text == label();
    }

    bool open(const QString& id) const override
    {
        if (id != path())
            return false;
        auto* area = vipGetMainWindow()->displayArea();
        auto* workspace = area->currentDisplayPlayerArea();
        if (!workspace) {
            workspace = new VipDisplayPlayerArea();
            area->addWidget(workspace);
        }
        if (!showTemperature(workspace))
            return false;
        VipDeviceOpenHelper::addToHistory(id);
        return true;
    }
};

static void registerTemperatureSearch()
{
    VipDeviceOpenHelper::registerHelper(new TemperatureSearch);
}
```

`registerHelper()` takes ownership. Register once during plugin initialization. If a reader already accepts the canonical path, the helper can inherit the default `open()`. The helper finds a resource by name. The reader opens the resource and supplies data to the processing pipeline.

`possibleFormats()` gathers suggestions from all helpers. When the user opens a suggestion, `fromFormat()` takes the **first** helper whose `validPathFromFormat()` returns a nonempty string. Reverse lookup through `fromValidPath()` follows the same rule with `formatFromValidPath()`. The file and shortcut helpers precede helpers appended by plugins. Use a distinctive label and a narrow recognition rule so another helper can still recognize its own entries.

The search field waits briefly after typing before requesting suggestions. It then calls the helpers on the GUI thread. For a remote signal catalog, populate a local index separately and query that index in `format()`. A network round trip for every completion would block interaction with the window.

## Extend Thermavip with a plugin

The supplied *SimpleGuiPlugin* brings these pieces together. It registers a plot-player customization, installs a dock that follows the selected player, and creates a workspace with six plots. Each plot shows sine and cosine signals. Its reader and writer illustrate how a plugin can add a file format alongside its interface features. The example also registers a command-line option.

Start with the example's `CMakeLists.txt` for the SDK build settings. It enables Qt's automatic meta-object compiler, builds a shared library, finds the `thermavip` package and installs the result in the plugin directory. Use the plugin's `load()` method for application-wide registrations. Use the per-player callback for objects that belong to a particular player. Keep a dock attached to the main window and create data sources in the workspace that will display them. These lifetimes allow the user to close one player or workspace and continue working with the others.

### Source guide

The links refer to revision `81363ac` of the `audit-remediation` branch.

| Topic | Source |
| --- | --- |
| Main window, workspaces, playback and opening data | [VipDisplayArea.h][area-h] · [VipDisplayArea.cpp][area-cpp] |
| Drag containers, splitters and tab positions | [VipDragWidget.h][drag-h] · [VipDragWidget.cpp][drag-cpp] |
| Player interfaces and customization hooks | [VipPlayer.h][player-h] · [VipPlayer.cpp][player-cpp] |
| Data and processing factories | [VipGui.h][gui-h] · [VipGui.cpp][gui-cpp] |
| VTK player and typed dispatcher registrations | [VipVTKPlayer.cpp][vtk-cpp] |
| Dock widgets and focus handling | [VipToolWidget.h][dock-h] · [VipToolWidget.cpp][dock-cpp] |
| Search helper contract, lookup order and built-in commands | [VipSearchLineEdit.h][search-h] · [VipSearchLineEdit.cpp][search-cpp] |
| Complete example plugin | [Plugin declarations][example-h] · [Plugin implementation][example-cpp] · [CMake configuration][example-cmake] |

[area-h]: ../../../src/Gui/VipDisplayArea.h
[area-cpp]: ../../../src/Gui/VipDisplayArea.cpp
[drag-h]: ../../../src/Gui/VipDragWidget.h
[drag-cpp]: ../../../src/Gui/VipDragWidget.cpp
[player-h]: ../../../src/Gui/VipPlayer.h
[player-cpp]: ../../../src/Gui/VipPlayer.cpp
[gui-h]: ../../../src/Gui/VipGui.h
[gui-cpp]: ../../../src/Gui/VipGui.cpp
[dock-h]: ../../../src/Gui/VipToolWidget.h
[dock-cpp]: ../../../src/Gui/VipToolWidget.cpp
[search-h]: ../../../src/Gui/VipSearchLineEdit.h
[search-cpp]: ../../../src/Gui/VipSearchLineEdit.cpp
[vtk-cpp]: ../../../src/Gui/VipVTKPlayer.cpp
[example-h]: ../../../src/Examples/Gui/SimpleGuiPlugin/plugin.h
[example-cpp]: ../../../src/Examples/Gui/SimpleGuiPlugin/plugin.cpp
[example-cmake]: ../../../src/Examples/Gui/SimpleGuiPlugin/CMakeLists.txt
