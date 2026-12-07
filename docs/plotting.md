# Plotting library

The *VipPlotting* library provides the widgets and graphics items used to display signals, images and 3D models in Thermavip. Its 2D plotting system is built on the Qt Graphics View framework and draws on Qwt. VTK support adds a 3D rendering view. A plugin that displays curves, histograms or camera frames can use the ordinary 2D library without VTK.

The same plotting item can display a static result or a continuously updated measurement. For example, a plugin can create one curve for a temperature channel and append measurements as they arrive. A camera display can reuse one spectrogram and replace its array for each frame. In both cases the plotting area controls when the screen is repainted.

| I want to display… | Widget or view | Item or data |
| --- | --- | --- |
| An oscilloscope trace or a calculated curve | `VipPlotWidget2D` | `VipPlotCurve` with `VipPointVector` |
| Counts in numeric intervals | `VipPlotWidget2D` | `VipPlotHistogram` with `VipIntervalSampleVector` |
| A camera image, thermal frame or 2D spectrogram | `VipImageWidget2D` | The area’s existing `VipPlotSpectrogram` with `VipNDArray` or `VipRasterData` |
| Regions of interest over a video | The same image area as the video | `VipPlotShape` or `VipPlotSceneModel` |
| A polar curve, gauge or pie chart | `VipPlotPolarWidget2D` | Polar axes and the corresponding curve, gauge or pie items |
| A mesh or other supported VTK dataset | `VipVTKGraphicsView` | `VipPlotVTKObject` with `VipVTKObject` |

For a CMake plugin using the installed SDK, link `VipPlotting` along with the SDK types and Qt modules you use. For example, after `find_package(thermavip CONFIG REQUIRED)`, a 2D plugin can use `target_include_directories(MyPlugin PRIVATE ${THERMAVIP_INCLUDE_DIRS})` and `target_link_libraries(MyPlugin PRIVATE VipPlotting VipCore VipDataType VipLogging ${THERMAVIP_QT_LIBRARIES_NO_GUI})`. Substitute your target name. For 3D, use an SDK built with `WITH_VTK` and link the VTK libraries used directly by your plugin. The installed package exposes `THERMAVIP_VTK_LIBRARIES` for a VTK-enabled installation.

## Widgets and plotting areas

A widget contains the **view**, an **area** organizes the axes and canvas, and a **plot item** represents the data. Use the widget in a Qt layout. Use its `area()` to configure the plot. Attach an item by setting its axes. The axes tell the item which area to join and how to map its data coordinates to the screen.

| Plotting area | Use |
| --- | --- |
| `VipPlotArea2D` | A Cartesian plot with bottom, left, top and right axes. The standard axes are bottom for x and left for y. |
| `VipPlotPolarArea2D` | A polar plot with radial and angular axes. The order of the axes supplied to an item determines which input coordinate represents radius. |
| `VipImageArea2D` | A Cartesian image area with a spectrogram and a color-map axis. |
| `VipVMultiPlotArea2D` | Several vertically stacked Cartesian plots sharing the horizontal scale, with separate vertical scales. |
| `VipMultiGraphicsView` | A view whose top-level graphics widget can lay out several independent areas, for example an image beside its histogram. |

The single-area widgets are declared in `VipPlotWidget2D.h`. The vertically stacked area is declared in `VipMultiPlotWidget2D.h`. Construct a `VipPlotWidget2D` with the `VipPlotWidget2D::VMulti` area type for a stacked plot. Each curve then uses the common `bottomAxis()` and the appropriate entry in `leftMultiAxis()`. For a generic function that works on different area types, pass an empty list to `area->standardScales(axes)`. It fills the list and returns the coordinate-system type to pass to `item->setAxes(axes, type)`.

### A first curve

The following function creates a widget suitable for a plugin panel. Call it from the GUI thread and add the returned widget to a layout. Thermavip already owns the `QApplication`.

```cpp
#include <VipPlotCurve.h>
#include <VipPlotWidget2D.h>

VipPlotWidget2D* makeTemperaturePlot(QWidget* parent)
{
    auto* view = new VipPlotWidget2D(parent);
    auto* area = view->area();
    area->bottomAxis()->setTitle("Time (s)");
    area->leftAxis()->setTitle("Temperature (deg C)");
    area->setMouseWheelZoom(true);
    area->setMousePanning(Qt::RightButton);

    VipPointVector samples;
    samples.append(VipPoint(0.0, 20.0));
    samples.append(VipPoint(0.5, 21.5));
    samples.append(VipPoint(1.0, 21.0));

    auto* curve = new VipPlotCurve("Sensor A");
    curve->setObjectName("sensorA");
    curve->setPen(QPen(Qt::darkRed, 2));
    curve->setRawData(samples);
    curve->setAxes(area->bottomAxis(), area->leftAxis(),
                   VipCoordinateSystem::Cartesian);
    return view;
}
```

The title identifies the curve in the legend. The QObject name `sensorA` gives a stylesheet a stable way to select this particular curve. After `setAxes()`, the area manages the item in its graphics hierarchy. Keep a pointer if the plugin needs to update the curve later, and stop updates before destroying the view.

### Axes, legends and interaction

Several curves can share the same two axes. To show a second quantity with different units, attach its curve to the bottom and right axes and make the right axis visible. For stacked traces, attach each curve to the vertical axis of its own panel. Both arrangements preserve horizontal alignment between measurements.

Automatic scaling uses the bounding intervals reported by the attached items. For a known operating range, call `axis->setAutoScale(false)` and `axis->setScale(minimum, maximum)`. Re-enable automatic scaling when the range should follow the data. For logarithmic values, `VipLog10ScaleEngine` in `VipScaleEngine.h` supplies a logarithmic scale engine. Use a positive data range. Scale engines compute intervals and ticks, while scale draws control the representation of ticks and labels.

The area provides `setMouseWheelZoom()`, `setMousePanning()` and `setMouseZoomSelection()`. Assign different mouse gestures to panning and region selection when both are needed. The default legend is available through `area->legend()`. Stacked plots can also have an inner legend per panel. A `VipToolTip` can display item-specific values under the pointer. For a spectrogram, `setToolTipText("x = #avalue0, y = #avalue1, value = #value")` reports the two axis values and the sample value. Available placeholders depend on the item.

## Plot items and their data

Most data items expose two interfaces. `setRawData()` takes the SDK type expected by the item. `setData()` accepts a `QVariant`, which is convenient when a processing already supplies its payload in that form. Spectrograms also accept a `VipNDArray` inside the variant. A scene-model item uses `setSceneModel()` to bind a collection of shapes.

| Item | Data or role | Common choices |
| --- | --- | --- |
| `VipPlotCurve` | Ordered pairs of x and y values | Lines, steps, sticks, dots, symbols, a filled curve or a function |
| `VipPlotHistogram` | One interval and value per bin | Columns, outline or lines |
| `VipPlotBarChart` | A `VipBarVector` with one or more bar values at each position | Compare categories or series |
| `VipPlotScatter`, `VipPlotQuiver` | `VipScatterPointVector` or `VipQuiverPointVector` | Display points or a field of arrows |
| `VipPlotMarker` | A `VipPoint` with optional label, symbol or guide lines | Mark a threshold, cursor or detected event |
| `VipPieItem`, `VipPieChart` | An individual sector or collection of sectors | Label and style the sectors of a polar chart |
| `VipPlotGrid`, `VipPlotCanvas` | Grid lines and the surface between axes | Style the background separately from the data |
| `VipPlotShape`, `VipPlotSceneModel` | One `VipShape` or a grouped `VipSceneModel` | Draw, select or edit regions of interest |

### Curves and histograms

Use `VipPlotCurve::Lines` for continuous measurements and `Steps` for a value held until the next sample. The renderer is optimized for signals ordered by x. A point with a NaN coordinate separates sections of a curve, which is useful when acquisition stops and resumes. Without a gap, a line between two valid samples suggests that the signal was measured throughout the interruption.

A curve can also display a function. For example, `curve->setFunction([](double x) { return std::sin(x); }, VipInterval(0.0, 6.28));` supplies a function and an initial x interval for scaling. Include `<cmath>` for this example. Use measured points when their timestamps or spacing are part of the data.

A histogram item draws the bins supplied by the caller. To calculate bins from an array, use `vipExtractHistogram()` in VipDataType or a histogram processing in VipCore. To display bins that a device already reports, construct the samples directly.

```cpp
#include <VipPlotHistogram.h>
#include <VipPlotWidget2D.h>

VipPlotHistogram* addHistogram(VipPlotArea2D* area)
{
    VipIntervalSampleVector bins;
    bins.append(VipIntervalSample(3, VipInterval(0, 10, VipInterval::ExcludeMaximum)));
    bins.append(VipIntervalSample(7, VipInterval(10, 20, VipInterval::ExcludeMaximum)));

    auto* histogram = new VipPlotHistogram("Counts");
    histogram->setStyle(VipPlotHistogram::Columns);
    histogram->setRawData(bins);
    histogram->setAxes(area->bottomAxis(), area->leftAxis(),
                       VipCoordinateSystem::Cartesian);
    return histogram;
}
```

Here the first column spans 0 to 10 and has height 3. Its right edge is excluded, so a measurement of exactly 10 belongs in the second bin. Keep the actual bin edges when displaying nonuniform intervals.

### Polar plots, gauges and pie charts

For a polar signal, decide which coordinate of each sample represents the angle. For an angle in x and a radius in y, the Axes example attaches the curve with `curve->setAxes(area->polarAxis(), area->radialAxis(), VipCoordinateSystem::Polar)`. Bind the radial axis first when the samples carry radius in x. Using the same order as the data prevents a plausible-looking plot with the two quantities interchanged.

For a single instrument reading, `VipPolarValueGauge` in `VipPolarWidgets.h` already contains the scale and value display. Configure its range once and update its value on the GUI thread. For example, `gauge->setRange(0.0, 100.0, 10.0)` gives a gauge with a ten-unit tick step, and `gauge->setValue(72.0)` displays a reading of 72. For a pie chart, `VipPieChart::setValues(values, titles)` creates the individual sectors. `pieItemAt(index)` then gives access to one sector for customization.

## Images, spectrograms and video

A `VipImageWidget2D` already contains the `VipPlotSpectrogram` used for its image. Retrieve it through `view->area()->spectrogram()`. For a scalar frame, each array element is a measurement and the color map determines its displayed color. For a color frame, the elements already contain pixel colors. Video uses the same item and supplies successive frames.

```cpp
#include <VipAxisColorMap.h>
#include <VipPlotSpectrogram.h>
#include <VipPlotWidget2D.h>

void showThermalFrame(VipImageWidget2D* view)
{
    VipNDArrayType<double, 2> frame(vipVector(32, 48));
    frame.fill(20.0);
    frame(10, 30) = 42.0;

    auto* area = view->area();
    area->colorMapAxis()->setColorMap(VipLinearColorMap::Fusion);
    area->colorMapAxis()->setVisible(true);
    area->spectrogram()->setData(QVariant::fromValue(VipNDArray(frame)));
}
```

In this example the hottest pixel is at **x = 30, y = 10**. Array indexing uses `(row, column)`. Plot and shape coordinates use `(x, y)`. This difference matters when a plugin draws detection boxes computed from array indices.

The color-map axis represents the measured value, independently of the two position axes. Automatic color scaling is useful for exploring an unknown range. For comparisons between successive frames, use a fixed color range so that the same temperature keeps the same color. Disable automatic scaling on the color-map axis, set its scale and set its grip interval to the intended limits. The grips select the interval mapped to the palette. `setContourLevels(levels)` adds lines of equal value to a scalar image. The optional second argument adds grips for moving those levels.

`VipRasterData` in `VipPlotRasterData.h` wraps a numeric array or a Qt image and can give it a plot origin. For example, to display a crop whose top-left pixel is at x = 30, y = 10 in the full frame, pass `VipRasterData(crop, QPointF(30, 10))` to the spectrogram’s `setRawData()`. An overlay expressed in full-frame coordinates then aligns with the crop. `VipRasterData::pick()` reads a value at a plot position and `extract()` retrieves a region.

### Regions of interest and annotations

Attach a shape to the image axes so that zooming or panning moves the image and the annotation together. Place the overlay above the image using its z value. The following example displays a rectangular measurement region.

```cpp
#include <VipPlotShape.h>
#include <VipPlotSpectrogram.h>
#include <VipPlotWidget2D.h>

VipPlotSceneModel* addSensorRegion(VipImageArea2D* area)
{
    VipShape sensor(QRectF(30, 10, 8, 4));
    sensor.setName(QStringLiteral("Sensor A"));
    VipSceneModel regions;
    regions.add(QStringLiteral("Sensors"), sensor);

    auto* overlay = new VipPlotSceneModel();
    overlay->setAxes(area->bottomAxis(), area->leftAxis(),
                     VipCoordinateSystem::Cartesian);
    overlay->setZValue(area->spectrogram()->zValue() + 1);
    overlay->setMode(VipPlotSceneModel::Resizable);
    overlay->setSceneModel(regions);
    return overlay;
}
```

`Fixed` allows selection, `Movable` allows translation, and `Resizable` also allows resizing. A `VipSceneModel` shares its contents explicitly. Once bound, changes to the model can appear in the plot, including edits made through another handle to the same shape. Use `regions.copy()` when the overlay should have independent geometry. The plotting item displays the region. Measurement functions such as `VipShape::statistics()` operate on the underlying numeric frame.

## Real-time display and streaming

A streaming display has three rates to consider. The instrument produces samples, the plugin publishes data to an item, and the GUI paints frames. For example, a sensor can deliver 1,000 measurements per second while its panel refreshes 30 times per second. The curve can retain all 1,000 samples in its history even though the user sees only 30 redraws.

`VipAbstractPlotArea::setMaximumFrameRate()` controls the area’s requested maximum display rate. It defaults to 60 frames per second on this branch. Changes can be combined before a repaint. A spectrogram supplied with several new arrays between paints can therefore display the latest array without showing every intermediate frame. The setting is a repaint limit. It does not impose an acquisition rate or promise a rendering deadline. Record required measurements in the acquisition or processing pipeline.

### Updating a curve from an acquisition thread

For a complete new trace, call `curve->setRawData(points)`. For new samples belonging to the existing trace, use `addSample()`, `addSamples()` or `updateSamples()`. The latter edits the stored `VipPointVector` under the item’s data lock. Appending a batch and trimming the old history in one call avoids a separate read, modification and write.

```cpp
#include <VipPlotCurve.h>

// The acquisition source supplies points in increasing x order.
void appendBatch(VipPlotCurve* curve, const VipPointVector& incoming)
{
    curve->updateSamples([&incoming](VipPointVector& history) {
        history.append(incoming);
        constexpr qsizetype maxPoints = 5000;
        if (history.size() > maxPoints)
            history.erase(history.begin(), history.begin() + (history.size() - maxPoints));
    });
}
```

Construct a batch before entering the callback and keep the callback short. The example limits the number of retained points. If samples arrive at irregular intervals and the user wants the most recent ten seconds, trim by the x coordinate instead. For multiple curves or images, create each item once and retain its pointer for the lifetime of the acquisition.

`VipPlotItemData::setData()` and `data()` provide a synchronized data-transfer interface. The streaming examples use it to update curves and raster frames from worker threads. Keep widget creation, axis changes, layout, styling and interaction in the GUI thread. Publish an owning frame or a buffer whose storage remains valid and stable while the renderer reads it. A view of camera memory that the driver immediately reuses needs an independent copy. Stop and join the producer before deleting the widget or its items.

### Choosing a rendering mode

`VipBaseGraphicsView::setRenderingMode()` selects the viewport for ordinary 2D views.

| Mode | Viewport | What to measure |
| --- | --- | --- |
| `Raster` | Standard `QWidget` with Qt raster painting | A baseline for curves, text, overlays and export-oriented plots. |
| `OpenGL` | `QOpenGLWidget` | Whether the target system benefits for the actual pens, fills and image sizes. |
| `OpenGLThread` | `QThreadOpenGLWidget` with a dedicated rendering thread | Whether moving rendering work improves interaction during sustained updates. |

The best mode depends on the platform, graphics driver, window size and plot contents. Compare modes at the same history length, frame-rate limit and antialiasing setting. A curve of ordered points, a video with contours and a dashboard of small plots can have quite different costs. Older throughput figures in the original guide describe particular workloads.

A standalone program can configure a `QSurfaceFormat` and install it with `QSurfaceFormat::setDefaultFormat()` before constructing its `QApplication`. A Thermavip plugin runs after application startup and uses the host’s existing OpenGL configuration. A view with an internal viewport, such as a VTK view, manages that viewport itself.

### Using the VipCore processing pipeline

A display processing connects a VipCore output to a plot item. It has an input for the data, an `item()` to attach to the area and asynchronous scheduling by default. This is convenient when a reader already publishes `VipAnyData` containing measurements, timestamps and units.

```cpp
#include <VipDisplayObject.h>

// Call during GUI setup, before starting the producer.
bool connectTemperatureChannel(VipProcessingObject* source, VipDisplayCurve* display,
                               VipPlotArea2D* area)
{
    if (!source || !display || !area || source->outputCount() == 0)
        return false;
    display->item()->setTitle("Sensor A");
    display->item()->setAxes(area->bottomAxis(), area->leftAxis(),
                             VipCoordinateSystem::Cartesian);
    display->propertyName("Sliding_time_window")->setData(10.0);
    return source->outputAt(0)->setConnection(display->inputAt(0));
}
```

For example, the caller can construct `new VipDisplayCurve(pool)` with its processing pool as parent. Set up both connections: `setAxes()` makes the item visible in the selected plot, and `setConnection()` lets samples reach the display. Start the producer after both are established.

| Display processing | Accepted data or behavior |
| --- | --- |
| `VipDisplayCurve` | A `VipPointVector` replaces the curve. A `VipPoint` appends a plotted point. A real scalar with a valid `VipAnyData` timestamp uses that timestamp as x. Complex series can display an extracted component. |
| `VipDisplayImage` | A `VipNDArray` or `VipRasterData` supplies an image. Complex data can go through component extraction. |
| `VipDisplaySceneModel` | A `VipSceneModel` or a `VipShape` supplies an overlay. |
| `VipDisplayHistogram`, `VipDisplayScatterPoints`, `VipDisplayQuiver`, `VipDisplayBars`, `VipDisplayMarker` | Connect processing output to the corresponding histogram, points, arrows, bars or marker item. |
| `VipDisplayVTKObject`, `VipDisplayFieldOfView` | Connect 3D data or a camera field of view to a VTK-enabled plot. These classes are declared in `VipDisplayVTKObject.h`. |

For a scalar stream, VipCore timestamps are in **nanoseconds**, while `Sliding_time_window` is in **seconds**. The display converts the window to nanoseconds before trimming appended points. A complete replacement vector supplies its own x coordinates and history. For a manually constructed `VipPoint` series whose x values are in seconds, manage the history in those units or convert x to nanoseconds before using this streaming window. Batching or dropping work in a VipCore input buffer is a separate decision from the plotting area’s repaint limit.

## Style sheets

Plotting style sheets provide a common way to set pens, brushes, fonts, axes, legends and interaction options. The API belongs to `VipPaintItem`, the base used by plotting items, scales and areas. To theme one plugin panel, call `view->area()->setStyleSheet(...)`. A sheet applied to the area can style its graphics children. Calling the QWidget stylesheet API on the outer view addresses a different set of objects.

The following local theme styles the area and grid, then selects the particular curve created in the first example. The syntax inside the string is the Thermavip plotting stylesheet language.

```cpp
#include <VipPlotWidget2D.h>

void applySensorTheme(VipPlotArea2D* area)
{
    area->setStyleSheet(QStringLiteral(R"(
        VipAbstractPlotArea {
            background: #222831;
            mouse-wheel-zoom: true;
            mouse-panning: rightButton;
        }
        VipPlotCanvas { background: #182028; }
        VipAbstractScale { label-color: white; title-color: white; pen: white; }
        VipPlotGrid { major-pen: 1px dot gray; }
        VipPlotCurve#sensorA {
            border: 2px solid yellow;
            curve-style: lines;
            attribute[clipToScaleRect]: true;
        }
    )"));
}
```

### Selectors and indexed properties

| Syntax | Meaning |
| --- | --- |
| `VipPlotCurve { … }` | Apply registered curve properties to matching items. Base-class rules can style several derived classes. |
| `VipPlotCurve#sensorA { … }` | Match the QObject name assigned with `setObjectName("sensorA")`. This form is supported on the documented branch. |
| `VipPlotItem:selected { … }` | Apply while an item is selected. The base also recognizes `hover`. Some subclasses define additional states. |
| `VipAbstractScale:top:!title { … }` | Match a top scale, excluding the title scale. |
| `VipAxisColorMap > VipSliderGrip { … }` | Match a grip whose immediate graphics parent is a color-map axis. |
| `major-pen[0]: 1px dot gray;` | Set an indexed property. `VipPlotGrid` accepts indices for the grid directions. Brackets here belong to the property name. |

Use the registered type names, keywords and enum spellings. For example, `curve-style` accepts `lines`, `steps`, `sticks`, `dots` or `none`. Curve-specific properties include `symbol`, `symbol-size`, `symbol-border`, `symbol-background` and `baseline`. A grid has `major-pen`, a color-map axis has `color-bar-width`, and a legend has `alignment` and `max-columns`. Qt widget subcontrols, arbitrary CSS selectors and whitespace descendant syntax are outside this parser’s supported forms.

### Parsing, applying and extending a theme

For an application-wide skin, `VipGlobalStyleSheet::setStyleSheet(text)` returns a boolean. The new global rules are picked up by paint items on subsequent paints. In a plugin, putting rules on the relevant area keeps their effects local. During style application, the library applies global rules first, then inherited rules from the graphics hierarchy, then the item’s own sheet. A local rule can therefore override the same property from a broader theme. When loading a user-editable theme, parse it first so the user can see which rule failed.

```cpp
#include <VipPlotWidget2D.h>
#include <VipStyleSheet.h>

bool applyPlotTheme(VipAbstractPlotArea* area, const QByteArray& source, QString& error)
{
    error.clear();
    const VipStyleSheet sheet = vipParseStyleSheet(source, area, &error);
    if (!error.isEmpty())
        return false;
    area->setStyleSheet(sheet);
    return true;
}
```

`vipKeyWordsForClass()` lists the registered properties for a class. A custom plot item can register additional keywords and their value parsers with `vipSetKeyWordsForClass()`, then handle those values in `setItemProperty()`. Forward inherited properties to the base implementation. To add a custom state, implement `hasState()` and preserve the base handling for selection, hover and object names.

## 3D models with VTK

`VipVTKGraphicsView` combines a `VipImageWidget2D` area with a VTK viewport. A `VipVTKObject` holds the dataset. A `VipPlotVTKObject` connects it to the plotting area and builds the VTK mapper and actor. The same view can contain 2D annotations. Attaching the item to the bottom and left axes identifies the host area. VTK still projects the model’s world coordinates through its camera.

The following function adds a model from a file supported by `VipVTKObject::load()`. For a first test, use a polygon mesh. Call this code on the GUI thread with a VTK-enabled SDK.

```cpp
#include <VipDisplayVTKObject.h>
#include <VipVTKGraphicsView.h>
#include <VipVTKObject.h>

bool addMesh(VipVTKGraphicsView& view, const QString& fileName, QString& error)
{
    VipVTKObject mesh = VipVTKObject::load(fileName, &error);
    if (!mesh)
        return false;

    auto* item = new VipPlotVTKObject();
    item->setRawData(mesh);
    item->setAxes(view.area()->bottomAxis(), view.area()->leftAxis(),
                  VipCoordinateSystem::Cartesian);
    if (!item->mapper()) {
        delete item;
        error = QStringLiteral("No plot mapper for this VTK dataset");
        return false;
    }
    item->setColor(QColor(Qt::lightGray));
    item->setEdgeVisible(true);
    view.resetCamera();
    view.refresh();
    return true;
}
```

The mapper depends on the dataset. The implementation handles polygonal data, graphs, structured, rectilinear and unstructured grids, structured points and composite datasets. For example, a `vtkPolyData` uses a polygon mapper. If the plugin already has a suitable `vtkDataObject*`, it can construct a `VipVTKObject` directly and supply it to the same plot item.

| Task | API |
| --- | --- |
| Set model appearance | `VipPlotVTKObject::setColor()`, `setOpacity()`, `setEdgeVisible()`, `setEdgeColor()`. The VTK actor and mapper are available through `actor()` and `mapper()`. |
| Inspect or select objects | `view.objects()`, `view.selectedObjects()`, `view.objectByName()`. `setTrackingEnable(true)` enables mouse tracking for cell and point information. |
| Inspect scalar data | `findPointAttributeBounds()` takes an attribute association, name and component. `table()` and `scalarBar()` expose the VTK lookup table and scalar legend. |
| Control the view | `resetCamera()` fits the objects. `currentCamera()` and `setCurrentCamera()` exchange a `VipFieldOfView`. `renderer()` and `renderWindow()` provide direct VTK access. |
| Capture a frame | `imageContent()` captures the render window as a `VipVTKImage`. `widgetContent()` produces a Qt image of the widget. |

For a stream of model updates, reuse the plot item and camera. Repeated camera resets make an object appear to jump as its bounds change. `setResetCameraEnabled(false)` disables automatic resets after the view is framed. The `VipDisplayVTKObject` processing examines the latest sample in a batch and updates when the underlying VTK object changes or its modification time increases. If a producer edits a dataset in place, publish a consistent dataset and ensure VTK sees the change through its modification-time mechanism. Keep actor, camera and render-window changes on the GUI side.

## Custom items and export

For a new visual representation, first check whether an existing item already accepts the desired data. A plugin showing event locations, for example, can often use a marker or a shape. A genuinely new item can derive from `VipPlotItemDataType<T>` to obtain typed storage through `rawData()` and `setRawData()`. Implement the required painting and appearance members. `draw(QPainter*, const VipCoordinateSystemPtr&)` receives the scale-to-screen mapping. `plotBoundingIntervals()` supplies data limits for automatic scaling. A custom item that paints correctly but reports no useful bounds may disappear when the user requests autoscaling.

For selection and tooltips, give the item an appropriate hit shape. Notify the area when geometry, data limits or appearance change. If overriding `setData()`, preserve the synchronization and update behavior of the base class. These details matter most when the item must respond to zoom and streaming at the same time.

`VipRenderObject` provides `saveAsImage()`, `saveAsPdf()` and `saveAsSvg()` for exporting a view. For example, `VipRenderObject::saveAsImage(view, fileName)` returns whether the operation succeeded. Exporting the rendered view preserves its axes, labels and overlays. To retain measurement values for subsequent calculations, save the original array or point vector separately.

## When the display differs from the data

| Observation | What to check |
| --- | --- |
| A curve has samples but the plot is empty | Check that the item has axes from the intended area. Inspect manual axis ranges and confirm they contain the sample coordinates. |
| A live curve shows one point or unexpectedly grows without bound | Check the payload. A point appends, a vector replaces. For a scalar, pass a valid sample time. Check the units used for the sliding window. |
| A thermal feature changes color while its numeric value stays constant | Check automatic color scaling and the grip interval across frames. |
| An ROI is offset or transposed | Compare the plotted x/y position with the array column/row. Include the plot origin when displaying a crop. |
| A stylesheet rule is ignored | Parse the sheet with an error string. Check the registered type and keyword, the QObject name, the immediate graphics parent and any item-local override. |
| A loaded 3D model is invisible | Check that the view is a VTK view, the item has a mapper, the axes belong to that view and the camera fits the visible bounds. |

## Examples

The following links point to the source used for this guide, on `audit-remediation` at revision `81363ac72c`.

| Example | What it demonstrates |
| --- | --- |
| [Gallery](../docs/gallery.md), [curve styles](../src/Examples/Plotting/CurveStyles/main.cpp), [histogram styles](../src/Examples/Plotting/HistogramStyles/main.cpp) | Plot types, symbols, fills and representations of bins. |
| [Axes](../src/Examples/Plotting/Axes/main.cpp), [stacked traces](../src/Examples/Plotting/VStack/main.cpp) | Multiple scales, polar coordinates and separate y ranges. |
| [CurveStreaming2](../src/Examples/Plotting/CurveStreaming2/main.cpp), [HeavyCurveStreaming](../src/Examples/Plotting/HeavyCurveStreaming/main.cpp) | Worker-produced data and the cost of drawing many changing curves. |
| [StreamingMandelbrot](../src/Examples/Plotting/StreamingMandelbrot/main.cpp), [SceneModel](../src/Examples/Plotting/SceneModel/main.cpp) | Frame replacement, color maps and interactive regions. |
| [StyleSheet](../src/Examples/Plotting/StyleSheet/main.cpp) | Themes for curves, bars, pies, histograms and images. |
| [StreamingCurvePipeline](../src/Examples/Gui/StreamingCurvePipeline/main.cpp) | A VipCore generator and several display processings connected to one plot. |
| [VTK view](../src/Plotting/VipVTKGraphicsView.h), [VTK plot and display items](../src/Plotting/VipDisplayVTKObject.h) | The public interfaces for rendering and inspecting 3D objects. |
| [Original plotting guide](../docs/plotting.md) | The overview on which this chapter is based. |
