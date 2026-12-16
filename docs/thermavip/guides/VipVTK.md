# VipVTK

Thermavip integrates VTK across DataType, Core, Plotting and Gui. This guide follows the source inspection. The tests below are proposed checks. No VTK runtime was exercised for this chapter.

## Build and entry points

The top-level [CMake configuration](../../../CMakeLists.txt) defaults `WITH_VTK` to OFF. Configure with `-DWITH_VTK=ON` to require VTK discovery. Inspect `HAS_VTK` in configuration and `VIP_WITH_VTK` in consumer code. Record the Qt and VTK versions and the active surface format when reporting display issues.

| Layer | Entry point | Responsibility |
|---|---|---|
| DataType | [VipVTKObject.h](../../../src/DataType/VipVTKObject.h), [VipVTKImage.h](../../../src/DataType/VipVTKImage.h) | Shared objects, locking, metadata and image support |
| Core | [VipVTKDevices.cpp](../../../src/Core/VipVTKDevices.cpp) | File loading and temporal PVD collections |
| Core | [VipVTKObjectProcessing.cpp](../../../src/Core/VipVTKObjectProcessing.cpp) | Filter inputs, locked algorithm invocation, output publication |
| Plotting | [VipDisplayVTKObject.cpp](../../../src/Plotting/VipDisplayVTKObject.cpp) | Display consumer, plot object, mapper and actor |
| Plotting | [VipVTKGraphicsView.cpp](../../../src/Plotting/VipVTKGraphicsView.cpp), [VipVTKWidget.cpp](../../../src/Plotting/VipVTKWidget.cpp) | Viewport, renderers, camera, GL context and interaction |
| Gui | [VipVTKPlayer.cpp](../../../src/Gui/VipVTKPlayer.cpp) | Player controls, object tree, field of view, attributes and axes |

## Ownership and filters

A `VipVTKObject` copy shares mutable data. There is no automatic copy on write. Retain the wrapper while using raw VTK pointers. Use `vipLockVTKObjects` for one object or a collection and retain the returned guards throughout access. Use `copy()` when an independent result is needed. After an in-place edit, update modification times for affected arrays and the exposed object through the appropriate VTK calls and `modified()`. Verify that another consumer should see the change before mutating shared data.

`VipVTKFileReader` handles individual files. `VipPVDFileReader::readData()` resolves a time index, visits referenced files and publishes parts through indexed outputs with source and time metadata. Check each output separately when a file is missing. A successful outer return may conceal a stale part.

To implement a filter, start with [VipVTKObjectProcessing.h](../../../src/Core/VipVTKObjectProcessing.h). The base exposes a multi-input initially sized to one and an output. Implement `applyAlgorithm(const VipVTKObjectList& inputs, qint64 time)`. The base collects data and attributes, selects the maximum sample time and locks the input collection around the call. It releases the locks before publishing. Exceptions and empty outputs follow error paths. Check the inherited name, output source, timestamp and generated attributes.

### Multi-input regression to add

The pinned `apply()` loop indexes `inputAt(0)` on every iteration. Single-input examples cannot detect this.

1. Connect two inputs carrying distinct polydata objects with 3 and 7 points, timestamps 100 and 200 ns and different attribute keys.
2. Use a diagnostic filter that records input identities, point counts and the supplied time. Queue one sample on each port and run once.
3. Expect the ordered counts 3 and 7, time 200, both attribute keys and one consumed sample per port. Repeat with two queued samples on port zero to expose unintended draining.
4. If reproduced, evaluate `inputAt(i)` and rerun single-input, empty-input and multi-input tests. This is a source finding with no patch applied.

## From data to pixels

`VipDisplayVTKObject::displayData()` examines the last datum. A changed pointer or increased `GetMTime()` triggers the plot update. A stale actor after an in-place edit warrants checking both values before adding repaint calls.

`VipPlotVTKObject::setData()` delegates to `buildMapperAndActor()`. Inspect the runtime class when geometry is invisible.

| VTK data | Mapper selected in this path |
|---|---|
| Polydata | vtkPolyDataMapper |
| Graph | vtkGraphMapper |
| Rectilinear, structured and unstructured grids, structured points | vtkDataSetMapper |
| Composite dataset | vtkCompositePolyDataMapper |

`VipVTKGraphicsView` derives from `VipImageWidget2D` and installs a `VipVTKWidget` viewport with full viewport updates. It disables VTK buffer swapping, manages layered renderers and coalesces `refresh()` through a queued `immediateRefresh()`. During background drawing, native painting brackets the widget's `paintGL()`. Check `touchCamera()` when camera changes leave projected geometry stale.

`VipVTKWidget` derives from `QOpenGLWidget`. It lazily creates a `vtkGenericOpenGLRenderWindow`, connects the interactor and context hooks, handles resize and forwards input. During painting it acquires `DisplayMutex`, locates the owning view, locks displayed objects and renders through the enabled interactor. Never wait for a GUI callback while holding an object lock needed by that paint.

## Evaluating threaded rendering

The 2D `QThreadOpenGLWidget` replays painter commands on a native window. VTK rendering here depends on the active widget context, Qt composition, VTK state, interactor callbacks and scene locks. Changing inheritance alone leaves those responsibilities unresolved.

Before considering migration, time scene preparation, lock acquisition and rendering separately. Prototype context creation and teardown first. Verify resize, high DPI, picking, camera controls, overlays, transparency, screenshots, concurrent object updates and player destruction. Compare against the current widget on the target GPU. See [RenderingArchitecture.md](../RenderingArchitecture.md) for the 2D comparison.
