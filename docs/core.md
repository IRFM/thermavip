# Core library

The *VipCore* library defines how Thermavip plugins exchange data, perform calculations, read devices and save their state. The same processing can run inside Thermavip or in a separate Qt application. For example, a temperature conversion can be tested by giving it one value and calling `update()`. Connected to a camera, it can perform the same calculation whenever a new frame arrives.

The main entry points are listed below. The processing example in [Using VipProcessingObject](#using-vipprocessingobject) and the device example in [Writing a temporal reader](#writing-a-temporal-reader) can be used together.

| Topic | Main types | Public header |
| --- | --- | --- |
| Save settings, objects and processing graphs | `VipArchive`, `VipBinaryArchive`, XML archives | `VipArchive.h`, `VipXmlArchive.h` |
| Locate files and load plugins | `VipPluginInterface`, `VipLoadPlugins`, directory helpers | `VipPlugin.h`, `VipEnvironment.h` |
| Exchange samples and connect processings | `VipAnyData`, `VipProcessingObject`, inputs, outputs and properties | `VipProcessingObject.h` |
| Read, write and play data | `VipIODevice`, `VipTimeRangeBasedGenerator`, `VipProcessingPool` | `VipIODevice.h` |
| Describe time windows and transform timestamps | `VipTimeRange`, `VipTimeRangeList`, `VipTimestampingFilter` | `VipTimestamping.h` |

## Archiving

Within Thermavip, an archive is used to save a session, copy a processing pipeline or store plugin settings. The `VipArchive` interface gives the same read and write operations for each format. The concrete archive determines where the data are stored.

| Archive | Typical use |
| --- | --- |
| `VipXOStringArchive` / `VipXIStringArchive` | Write XML into a `QString` or read XML from a string. Convenient for inspecting an example or testing a serializer. |
| `VipXOfArchive` / `VipXIfArchive` | Write or read an XML file. These are the file counterparts of the string archives. |
| `VipBinaryArchive` | Store named entries in Thermavip’s binary format. It can write into a `QByteArray` or operate on a Qt device. |
| `VipH5Archive` | Store structured data in an HDF5 archive when the SDK includes HDF5 support. See `VipH5Archive.h`. |

### Writing and reading named values

Use `content(name, value)` to write a named value. When reading, pass a writable variable of the expected type. Use `start(name)` and `end()` to group related fields. In XML, put multiple top-level fields under **one root element**. Two sibling elements without an enclosing root cannot be opened as an XML document on this branch.

```cpp
#include <VipXmlArchive.h>

bool roundTripCalibration()
{
    VipXOStringArchive out;
    if (!out.start("calibration") ||
        !out.content("gain", 2.0) ||
        !out.content("unit", QStringLiteral("K")) ||
        !out.end())
        return false;

    VipXIStringArchive in(out.toString());
    double gain = 0.0;
    QString unit;
    return in.isOpen() && in.start("calibration") &&
           in.content("gain", gain) && in.content("unit", unit) &&
           in.end() && gain == 2.0 && unit == QStringLiteral("K");
}
```

The same `content()` calls work with a binary archive. Construct a writer with `VipBinaryArchive out(&bytes, QIODevice::WriteOnly)`, where `bytes` is a `QByteArray`. After the writer goes out of scope, construct the reader with `VipBinaryArchive in(bytes)`. Test an archive operation before using its result. `hasError()` and `errorString()` describe archive errors, and `currentPosition()` identifies the enclosing nodes.

### Archiving QObject-derived types

The archive can serialize a derived object through a base pointer. This requires two registrations with different purposes. `VIP_REGISTER_QOBJECT_METATYPE(T*)` makes the concrete QObject type available to the SDK’s metatype and factory mechanism. `vipRegisterArchiveStreamOperators<T*>()` tells the archive which functions read and write that type’s fields. Define a constructor that can be called without arguments if the factory must recreate the object.

The following header defines a settings object and its archive operators. Add the header to a target with Qt AUTOMOC enabled.

```cpp
#pragma once
#include <VipArchive.h>

class SensorSettings : public QObject
{
    Q_OBJECT
public:
    double gain = 1.0;
};
VIP_REGISTER_QOBJECT_METATYPE(SensorSettings*)

inline VipArchive& operator<<(VipArchive& ar, const SensorSettings* settings)
{
    return ar.content("gain", settings->gain);
}

inline VipArchive& operator>>(VipArchive& ar, SensorSettings* settings)
{
    return ar.content("gain", settings->gain);
}
```

Register the operators once, for example in the plugin’s `load()` member, with `vipRegisterArchiveStreamOperators<SensorSettings*>();`. The operator declarations must be visible there. If a derived class adds its own fields, give it its own metatype registration and operators. For a registered QObject hierarchy the archive calls the matching operators in inheritance order, starting with the base class. Each operator handles the fields introduced by its own class.

There are two ways to read an object. Pass a pointer to an existing compatible object to `content()` to restore its fields. Alternatively, `read(name)` returns a `QVariant` holding a pointer to a newly constructed object. In the latter case the caller takes responsibility for the object. For example, after registering the operators above, the following function checks a factory round trip.

```cpp
#include "SensorSettings.h"
#include <VipXmlArchive.h>
#include <memory>

bool restoreNewSettings()
{
    SensorSettings original;
    original.gain = 2.5;
    QObject* object = &original;
    VipXOStringArchive out;
    if (!out.content("sensor", object))
        return false;

    VipXIStringArchive in(out.toString());
    if (!in.isOpen())
        return false;
    std::unique_ptr<SensorSettings> restored(in.read("sensor").value<SensorSettings*>());
    return restored && restored->gain == original.gain;
}
```

Value types can also be stored in a `QVariant`. For a custom value type, Qt metatype declaration makes the type identifiable. Its contents still need a supported representation. The archive uses registered archive operators where available and can fall back to Qt stream operators. Test both writing and reading before using a new type in a session.

### Optional fields and deserialization progress

When a plugin adds a setting, earlier sessions may lack that field. Save the reader’s position before trying an optional read. On success, discard the checkpoint and keep the new position. On failure, restore the checkpoint and use the old default. Use this pattern for fields whose absence is expected. Fail the read when a required field is missing.

```cpp
// Inside the reader, after entering the settings node.
double offset = 0.0;
ar.save();
if (ar.content("offset", offset)) {
    ar.discardSave();
} else {
    ar.restore();
    offset = 0.0;
}
```

`VipArchive::save()` records a cursor and archive state in memory. To write settings to disk, use a file archive. For a large read, connect `VipArchive::rangeUpdated`, `valueUpdated` and `textUpdated` to `VipProgress::setRange`, `setValue` and `setText` before opening the input. Progress reporting depends on the archive or serializer emitting these signals. A plugin performing its own long operation can construct a `VipProgress`, update it after each chunk and check `canceled()` if it enables cancellation with `setCancelable(true)`.

## Access to configuration files and directories

The functions in `VipEnvironment.h` locate files relative to the application or the current user. Use them instead of assuming that the working directory is the Thermavip installation. In a separate executable the application directory and Qt application identity belong to that executable.

| Function | Location in this implementation |
| --- | --- |
| `vipGetDataDirectory()` | Persistent Thermavip data for the current user. A suitable base for a plugin’s own settings directory. |
| `vipGetTempDirectory()` | Thermavip subdirectory of the platform temporary directory. A plugin can remove its temporary files when it finishes. |
| `vipGetLogDirectory()`, `vipGetLogPluginsDirectory()` | The user data directory’s `Log/` and `Log/Plugins/` directories. |
| `vipGetPerspectiveDirectory()`, `vipGetUserPerspectiveDirectory()` | Both functions currently resolve to `Perspectives/` under the user data directory. |
| `vipGetPluginsDirectory()` | `VipPlugins/` beside the application executable. |
| `vipGetUserPluginsDirectory()` | `VipPlugins/` under the user data directory. This helper returns the path. Create the directory if your code needs to write into it. |

For a plugin-specific INI file, for example, use `QSettings settings(QDir(vipGetDataDirectory()).filePath("SensorTools.ini"), QSettings::IniFormat);`. Session-dependent settings can instead be included in the plugin or processing archive so that each saved session carries its own values.

## Plugins

A C++ Thermavip plugin is a Qt shared library. One QObject implements `VipPluginInterface` and serves as the entry point. The plugin may supply several processing classes, readers and writers through that one interface.

### Minimal plugin

The following example uses the installed Thermavip CMake package. Use a Qt installation and compiler compatible with the Thermavip application that will load the library. The loader also compares the major and minor SDK version returned by `vipVersion()` with the application version. `pluginVersion()` is the plugin’s own release number.

```cmake
cmake_minimum_required(VERSION 3.16)
project(SensorTools LANGUAGES CXX)

find_package(thermavip CONFIG REQUIRED)
set(CMAKE_AUTOMOC ON)

add_library(SensorTools SHARED SensorPlugin.h SensorPlugin.cpp)
target_compile_features(SensorTools PRIVATE cxx_std_17)
target_include_directories(SensorTools PRIVATE ${THERMAVIP_INCLUDE_DIRS})
target_link_libraries(SensorTools PRIVATE VipCore VipDataType VipLogging
                                         ${THERMAVIP_QT_LIBRARIES_NO_GUI})
install(TARGETS SensorTools
        LIBRARY DESTINATION "${THERMAVIP_PLUGIN_DIR}"
        RUNTIME DESTINATION "${THERMAVIP_PLUGIN_DIR}")
```

Use the following declaration in `SensorPlugin.h`. `Q_PLUGIN_METADATA` exports the Qt plugin entry. `Q_INTERFACES` allows the loader to obtain the `VipPluginInterface` from the plugin QObject.

```cpp
#pragma once
#include <VipPlugin.h>

class SensorPlugin : public QObject, public VipPluginInterface
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID PluginInterface_iid)
    Q_INTERFACES(VipPluginInterface)
public:
    LoadResult load() override;
    QString author() override { return QStringLiteral("Sensor group"); }
    QString description() override { return QStringLiteral("Sensor calibration tools"); }
    QString link() override { return {}; }
    QByteArray pluginVersion() override { return "1.0.0"; }
};
```

```cpp
// SensorPlugin.cpp
#include "SensorPlugin.h"

VipPluginInterface::LoadResult SensorPlugin::load()
{
    // Register plugin-specific archive operators and extensions here.
    return Success;
}
```

`load()`, `author()`, `description()` and `link()` are required. Use `unload()` to stop plugin-owned activities and release resources. Optional `save(VipArchive&)` and `restore(VipArchive&)` hooks store plugin-wide session state. Store the settings of an individual processing on that processing. Two instances may use different settings in the same session.

### Discovery and load order

At startup Thermavip looks for a user `Plugins.ini` first and otherwise uses the one in the installation plugin directory. If there are no configured categories, the application enumerates the installation and user plugin folders. If categories exist, it uses the entries of the selected section in order. The default section is `Default`.

```ini
[Default]
plugin/1/name = SensorTools
plugin/2/name = ImageProcessing
```

Use the plugin names available in the installation. Keep the entries consecutive. The reader stops at the first missing name. `--plugin-section MySection` selects another section, while `--plugins` accepts an explicit comma-separated list. When resolving a name at startup, the application tries the user location first and then the installation location if needed. `VipLoadPlugins::instance().loadedPluginNames()` reports the loaded names. If a library is present but its processing class cannot be found, check the plugin load result, the processing’s metatype registration and the types it declares as acceptable inputs.

## Asynchronous Agents Library

Within Thermavip, a **processing** or **agent** is a `VipProcessingObject` with inputs, outputs and properties. A connection carries a sample from one processing to another. A processing that multiplies a measurement by a gain needs one input for the measurement, one property for the gain and one output for the result. The same class can run synchronously in a file conversion or asynchronously during acquisition.

### Data exchanged between processings

A `VipAnyData` contains a payload stored as a `QVariant`, a `qint64` timestamp, a source identifier and a `QVariantMap` of attributes. A timestamp is expressed in nanoseconds. `VipInvalidTime` represents an unspecified time. Zero can be a valid time, for example at the beginning of a recording. The payload can be a scalar, a `VipNDArray`, a `VipPointVector`, a histogram, a scene model or another supported Qt metatype.

Use `sample.data()` for the underlying variant and `sample.value<T>()` when the expected type is known. `Name`, `XUnit`, `YUnit` and `ZUnit` are common attributes. An image can use `ZUnit` for the quantity shown on its color scale. The source identifier normally refers to the producing object in the current process.

Within `apply()`, `create(payload, initialAttributes)` prepares an output sample with the processing as its source and merges its attributes. It initially uses the processing time, usually obtained from the parent pool. For an operation on one acquired sample, copy the **input timestamp** explicitly. Otherwise a delayed asynchronous calculation can label an older measurement with the pool’s current time. Update units when the calculation changes the measured quantity.

### Using VipProcessingObject

Declare the ports with `VIP_IO` inside a QObject class and implement `apply()`. The Qt class information gives Thermavip a description, category and optional icon. A `Q_CLASSINFO` entry named after a port describes that port. The following processing preserves the time and attributes of its input.

```cpp
// SensorGain.h
#pragma once
#include <VipProcessingObject.h>

class SensorGain : public VipProcessingObject
{
    Q_OBJECT
    VIP_IO(VipInput sample)
    VIP_IO(VipProperty gain)
    VIP_IO(VipOutput result)
    Q_CLASSINFO("description", "Multiply a sensor measurement by its gain")
    Q_CLASSINFO("category", "Sensors/Calibration")
    Q_CLASSINFO("gain", "Multiplier applied to each measurement")

public:
    explicit SensorGain(QObject* parent = nullptr) : VipProcessingObject(parent)
    {
        propertyAt(0)->setData(1.0);
    }

    bool acceptInput(int index, const QVariant& v) const override
    {
        return index == 0 && v.canConvert<double>();
    }

protected:
    void apply() override
    {
        const VipAnyData in = inputAt(0)->data();
        bool sampleOK = false;
        bool gainOK = false;
        const double value = in.data().toDouble(&sampleOK);
        const double factor = propertyAt(0)->data().data().toDouble(&gainOK);
        if (!sampleOK || !gainOK) {
            setError(QStringLiteral("Expected a numeric sample and gain"), WrongInput);
            return;
        }
        VipAnyData out = create(QVariant(value * factor), in.attributes());
        out.setTime(in.time());
        outputAt(0)->setData(out);
    }
};
VIP_REGISTER_QOBJECT_METATYPE(SensorGain*)
```

Include the class in the plugin target so Qt processes its `Q_OBJECT` declaration. Registration makes the concrete processing available to the SDK’s type discovery and object factory. `acceptInput()` describes compatibility to callers that search for processings. The conversion check in `apply()` also handles a variant whose type supports conversion but whose actual contents cannot be converted.

### Connecting and running a synchronous pipeline

The following example connects two instances. The first multiplies by two and the second by three. Calling `update()` on the second processing asks its upstream processing for an update first.

```cpp
#include "SensorGain.h"

bool checkGainChain()
{
    SensorGain first, second;
    first.propertyAt(0)->setData(2.0);
    second.propertyAt(0)->setData(3.0);
    if (!first.outputAt(0)->setConnection(second.inputAt(0)))
        return false;

    first.inputAt(0)->setData(VipAnyData(QVariant(4.0), 1000000));
    if (!second.update() || first.hasError() || second.hasError())
        return false;
    const VipAnyData result = second.outputAt(0)->data();
    return result.value<double>() == 24.0 && result.time() == 1000000;
}
```

One output can feed **several inputs or properties**. An ordinary connected input has one upstream output. To combine several independent sources in one processing, declare several inputs or a `VipMultiInput`. QObject parentage controls ownership. Calling `setConnection()` connects the data path and leaves ownership with the caller or the existing parent.

### Inputs, outputs and properties

| Port | What happens when a value arrives | How a processing uses it |
| --- | --- | --- |
| `VipInput` | Stores incoming data and may schedule an asynchronous update. | `data()` reads the next available sample. `probe()` inspects it without consuming it. `allData()` retrieves the available batch. |
| `VipProperty` | Replaces the current setting. An output can also drive the property. | Read it as often as needed. Changing a gain alone does not schedule another calculation. |
| `VipOutput` | Records the published result and sends it to the connected sinks. | Call `setData()` to publish a sample. Reading the output retrieves its current result. |
| `VipMultiInput`, `VipMultiOutput`, `VipMultiProperty` | Group a variable number of ports of one kind. | Resize the group before connecting its members. Use the individual members as ordinary ports. |

Read each input **once per sample** in `apply()`, then take the value, time and attributes from that local `VipAnyData`. Two calls to `data()` on a queued input can read two different samples. `status()` distinguishes an input which has never received data (negative), a previously read value with no new sample (zero), and pending data (positive).

Use `inputAt(i)`, `outputAt(i)` and `propertyAt(i)` for the flattened lists. The indices are separate for each kind of port. The named accessors include `inputName()`, `outputName()` and `propertyName()`. The top-level accessors preserve groups. For example, a processing whose first declaration is a `VipMultiInput` can use `topLevelInputAt(0)->toMultiInput()->resize(2)` before wiring `inputAt(0)` and `inputAt(1)`.

### Scheduling strategies

The default strategy is `OneInput | NoThread`. A synchronous processing runs when a caller invokes `update()`. Its input keeps the most recently supplied sample. If a producer calls `setData()` three times before a synchronous update, the calculation sees the third sample. Changing the list type to FIFO does not turn a synchronous processing into a recorder.

An asynchronous processing attempts to schedule work when an input receives data. The producer can continue while the calculation runs. Use `setScheduleStrategy(flag, on)` to change one flag and `setScheduleStrategies(flags)` to replace the entire combination.

| Flag | Effect in this implementation |
| --- | --- |
| `OneInput` | The default readiness rule. At least one input must have a new sample. Normally every input must have received a value at least once. This flag has value zero. To switch back from `AllInputs`, clear `AllInputs`. |
| `AllInputs` | Every input must have new data. This tests the freshness of each input. Align samples by time in the calculation when the application requires it. |
| `Asynchronous` | An input change can schedule `apply()` on the processing’s internal worker. With synchronous scheduling, updating a leaf also requests updates from its input sources. |
| `NoThread` | A synchronous update runs in the calling thread. Clearing the flag sends the work to the worker and the synchronous caller waits for it. |
| `AcceptEmptyInput` | Relaxes the requirement that every input has received a first sample. The selected freshness rule still applies. Handle missing payloads in `apply()`. |
| `SkipIfBusy` | Declines an update when the worker already has work pending. Useful when processing every trigger would add latency. |
| `SkipIfNoInput` | Checks again for new input when a task actually runs. If none remains, the run is skipped and queued work can be cleared. |

`update(true)` bypasses the normal input-readiness check. The processing must still be enabled, and other scheduling rules can still prevent a calculation. The boolean returned by `update()` indicates whether the update was accepted. Read `hasError()` to find out whether the calculation itself reported an error. For asynchronous work, wait for completion before inspecting the final output.

### Input buffers and processing time

A live preview usually needs the newest frame. A measurement pipeline may need every sample in acquisition order. Select the input policy while constructing the pipeline, before starting the producer.

| Input policy | Behavior during asynchronous acquisition |
| --- | --- |
| `VipDataList::FIFO` | Reads the oldest pending sample first. This is the default list type. |
| `VipDataList::LIFO` | Reads the most recently queued sample first. Older samples can remain pending. |
| `VipDataList::LastAvailable` | Keeps the latest sample. An incoming frame can replace one which has not yet been processed. |

```cpp
// Configure an existing SensorGain before starting acquisition.
gain.inputAt(0)->setListType(VipDataList::FIFO, VipDataList::Number, 128);
gain.setScheduleStrategy(VipProcessingObject::Asynchronous);
gain.inputAt(0)->setData(VipAnyData(QVariant(12.0), 2000000));

// Here the producer has stopped. Wait up to one second for this node.
const bool finished = gain.wait(false, 1000);
```

A bounded queue limits memory and latency. It cannot guarantee that every sample survives a producer that remains faster than its consumer. Use `VipDataList::Number` for a sample-count limit or `MemorySize` for a limit based on estimated bytes. They can be combined. Configure an individual input with `setListType()`, a pool with its list-limit setters, or application-wide policy with `VipProcessingManager`. A plugin that only changes its own pipeline can usually set limits locally.

### Errors, completion and thread safety

A processing reports an expected failure with `setError(message, code)` and returns from `apply()`. Use `WrongInput` for an unsuitable sample or a more specific code where appropriate. The framework clears the previous error before the next calculation. A failed calculation can leave the preceding output visible. Check the error before interpreting that output as a new result.

`error(QObject*, const VipErrorData&)` reports a failure. `processingDone` reports completion of a processing run. Logging for an error code can be controlled with `setLogErrorEnabled()`. To diagnose a slow stage, enable timing with `setComputeTimeStatistics(true)` and inspect `processingTime()` and `processingRate()`. The reported duration is in nanoseconds. The clock used for this measurement on this branch has millisecond resolution.

The framework synchronizes updates, its error state and sample transfer through the ports. A plugin’s own mutable members still need a clear ownership or locking rule. Configure connections, resize multi-ports and finish constructing objects before starting a producer. Use Qt signals to deliver GUI work to the GUI thread. During shutdown, stop the producer and call `wait()` while the derived processing and the data used by `apply()` are still alive. `wait(false, timeoutMs)` waits for the current processing. The default also waits for sources.

### Reusing and grouping processings

For a short calculation, `vipProcessingFunction` in `VipProcessingFunction.h` can construct a processing from a callable with a concrete signature. Each argument becomes an input. An ordinary return value gives one output, a pair gives two, a tuple gives one per element and a void return gives none. A `VipAnyData` argument provides access to metadata and time. A named, registered processing class is a suitable choice when the application must recreate the operation from an archive.

`VipProcessingList` chains processings in order. Add stages with `append()` or `insert()`. Each added stage needs at least one input and one output. `VipProcessingBlock` represents an internal graph as one processing. Parent the children to the block, size its exposed multi-ports and then map external ports with `setInputConnection()`, `setPropertyConnection()` and `setOutputConnection()`. The block runs its internal processings synchronously and owns them.

Before writing another processing, check the classes already available in Core.

| Task | Examples | Header |
| --- | --- | --- |
| Convert or normalize values, maintain running statistics | `VipConvert`, `VipNormalize`, `VipClamp`, `VipRunningAverage`, `VipRunningMedian` | `VipStandardProcessing.h` |
| Convert a stream of scalar measurements into a curve | `VipNumericValueToPointVector` | `VipStandardProcessing.h` |
| Combine inputs or apply arithmetic | `VipBaseDataFusion`, `VipNumericOperation` | `VipStandardProcessing.h` |
| Rotate, mirror, crop, threshold or resize images | `VipRotate90Right`, `VipMirrorH`, `VipImageCrop`, `VipThresholding`, `VipResize` | `VipImageProcessing.h` |
| Extract a region’s histogram, profile or statistics | `VipExtractHistogram`, `VipExtractPolyline`, `VipExtractStatistics` | `VipExtractStatistics.h` |

A VipDataType function calculates a result from values supplied by the caller. A VipCore processing wraps a calculation in a graph with ports, scheduling, timestamps and configuration. For example, use a histogram processing when a video player must recalculate a region’s histogram as frames arrive.

## I/O devices

`VipIODevice` extends `VipProcessingObject` with an open mode, device type, path and time interface. A reader publishes data through outputs. A writer consumes inputs. **Device type** describes how the data can be accessed. **Open mode** describes whether this instance reads, writes or does both.

| Device type | Typical data | Main implementation point |
| --- | --- | --- |
| `Temporal` | Recorded video, a sampled signal or a computed sequence with known sample times | A reader supplies a time window and implements `readData(time)`. |
| `Sequential` | A camera or instrument that produces samples as they arrive | Implement `enableStreaming(bool)` to start and stop production. Publish each sample with its acquisition time. |
| `Resource` | A single image, calibration array or scene | Publish one value. `VipAnyResource` provides a ready-made in-memory source. |
| `FileHandler` | A file whose format needs a custom opening action | Derive from `VipFileHandler` and implement its path-based open operation. |

A subclass of `VipIODevice` implements `supportedModes()`, `deviceType()` and `open()` unless a base class already supplies them. In `open()`, validate the requested mode, prepare the data source and call `setOpenMode(mode)` on success. A file reader can implement `probe(path, firstBytes)` to recognize its format. When the application searches for a reader, `possibleReadDevices()` takes the path and leading bytes into account. `possibleWriteDevices()` helps discover suitable writers.

### Writing a temporal reader

`VipTimeRangeBasedGenerator` supplies the conversion between sample positions and times. Use `setTimeWindows(start, count, sampling)` for uniformly spaced samples, or `setTimestamps(times)` for a list of acquisition times. A **position** is an integer sample index. A **time** is in nanoseconds. At 10 Hz the period is 100,000,000 ns, so a sequence of three samples starting at zero ends at 200,000,000 ns.

```cpp
// RampReader.h
#pragma once
#include <VipIODevice.h>

class RampReader : public VipTimeRangeBasedGenerator
{
    Q_OBJECT
    VIP_IO(VipOutput sample)
public:
    explicit RampReader(QObject* parent = nullptr)
        : VipTimeRangeBasedGenerator(parent) {}

    bool open(VipIODevice::OpenModes mode) override
    {
        if (mode != VipIODevice::ReadOnly)
            return false;
        setTimeWindows(0, 3, 100000000);
        setOpenMode(mode);
        return true;
    }

protected:
    bool readData(qint64 time) override
    {
        const qint64 pos = computeTimeToPos(time);
        if (pos < 0 || pos >= size())
            return false;
        VipAnyData sample = create(QVariant(10.0 + double(pos)));
        sample.setTime(time);
        outputAt(0)->setData(sample);
        return true;
    }
};
VIP_REGISTER_QOBJECT_METATYPE(RampReader*)
```

Call the device’s public `read(time)` function to request a sample. It applies the device’s time handling before calling the protected `readData()`. Use `posToTime()`, `timeToPos()`, `nextTime()`, `previousTime()` and `closestTime()` to navigate a recording. On a temporal device, the framework assigns output samples the device’s public time. This matters when a `VipTimestampingFilter` maps acquisition times onto a different playback timeline.

### File access, streaming and recording

For a file-based reader, set its parameters and path before calling `open(ReadOnly)`. A subclass can use `createDevice()` to obtain a Qt `QIODevice` through the selected `VipMapFileSystem`. This lets the same reader consume bytes from a mapped file system. Code which requires seeking should check that the underlying device supports it. `VipPath` and the file-system interfaces are declared in `VipMapFileSystem.h`. A caller can also supply a Qt device using `setDevice()`. A close override should call `VipIODevice::close()` as documented and release subclass resources.

A sequential device starts or stops acquisition in `enableStreaming()`. Callers use `startStreaming()`, `stopStreaming()` or `setStreamingEnabled()`. Publish a new `VipAnyData` for each acquired sample. Downstream asynchronous inputs then schedule their own processings. Use a temporal reader when a user needs to seek backward in recorded data. A live sequential source has no recorded sequence to seek through.

A write-only device consumes samples in `apply()`. Open it for writing before connecting or starting the producer. With synchronous scheduling the caller invokes `update()`. With asynchronous scheduling the input drives the writer. Stop acquisition, wait for pending writes and then close the writer. Built-in examples include `VipTextFileReader`, `VipTextFileWriter`, `VipImageReader`, `VipImageWriter`, `VipCSVReader` and `VipCSVWriter`. `VipArchiveRecorder` and `VipArchiveReader` record and replay data streams. A session archive serves a different purpose. It preserves the processing setup.

## Processing pools and playback

A `VipProcessingPool` groups devices and processings under one QObject parent and coordinates their timelines. A pool with temporal devices can seek and play. A pool can also start and stop sequential devices. Its time window combines the windows of eligible open, enabled temporal readers. This implementation excludes single-sample devices when collecting those windows. A resource such as a calibration image therefore need not extend the duration of a recording.

The following example combines the two classes defined above. The pool owns both heap objects. The reader produces 11 at position 1, the processing applies a gain of two, and the final sample keeps the time of 100 ms.

```cpp
#include "RampReader.h"
#include "SensorGain.h"

bool checkTimedPipeline()
{
    VipProcessingPool pool;
    auto* reader = new RampReader(&pool);
    auto* gain = new SensorGain(&pool);
    reader->setObjectName("ramp");
    gain->setObjectName("calibration");
    gain->propertyAt(0)->setData(2.0);

    if (!reader->open(VipIODevice::ReadOnly) ||
        !reader->outputAt(0)->setConnection(gain->inputAt(0)))
        return false;
    if (!pool.read(100000000) || !gain->update() || gain->hasError())
        return false;

    const VipAnyData out = gain->outputAt(0)->data();
    return out.value<double>() == 22.0 && out.time() == 100000000;
}
```

Use `pool.read(time)` or `seek(time)` for a time in nanoseconds, and `seekPos(index)` for a position. `play()` starts playback and `stop()` stops it. `setPlaySpeed()` changes playback speed. An asynchronous consumer can still be working after a read. Wait on that consumer when its result is required. The pool’s own `wait()` stops playback and streaming before it waits for its child processings.

### Archiving a pipeline

Parent the devices and processings that belong to a pipeline to the pool. Give them meaningful, distinct object names. A saved connection refers to named objects and ports, so stable names also make the graph easier to inspect.

The standard `VipProcessingObject` serializer writes its name, attributes, scheduling flags, enabled and visibility state, port definitions, property data and connection descriptions. A custom class can register additional archive operators for state it introduces. For example, the `SensorGain` multiplier is already a `VipProperty`. It does not need another serializer for that field. A custom reader that stores an acquisition-specific setting outside its declared properties may need one.

Archiving the pool writes its serializable direct child processings. During restoration the reader recreates the registered classes, parents them to the new pool, opens readable devices, restores connections and attempts to return to the saved time. The plugin that supplies a custom class must be loaded when the graph is restored. Check that external input files and device settings are still available.

```cpp
#include <VipIODevice.h>
#include <VipXmlArchive.h>

QString savePipeline(VipProcessingPool& pool)
{
    VipXOStringArchive out;
    VipProcessingPool* object = &pool;
    if (!out.content("pipeline", object))
        return {};
    return out.toString();
}
```

For a live graph display, use the snapshot functions in `VipProcessingSnapshot.h`. `vipSaveBinarySnapshot(&pool)` and `vipSaveXMLSnapshot(&pool)` capture topology and descriptive information such as class names, errors and timing. Loading a snapshot updates `VipProcessingSnapshot` objects in the destination pool. To recreate executable processings use the full pool archive. To retain the sequence of measurements use a recorder.

### Choosing what to save

| What the user wants to do later | What the plugin should save |
| --- | --- |
| Reopen the same processing graph and keep editing it | Archive the pool and its registered processing classes. Store each custom setting needed to reopen its devices. |
| Inspect the structure or status of a remote pipeline | Save a snapshot, then load it into a separate pool used for inspection. |
| Replay the measurements even if the acquisition hardware is gone | Record the data stream, including its timestamps. A device path in a session identifies where the data came from. |

## Other Core services used by plugins

**Type discovery.** A plugin that offers a choice of compatible operations can call `VipProcessingObject::validProcessingObjects(inputs)` with a `QVariantList` of representative inputs. The result groups processing descriptions by category. The declared port counts, accepted input types and display hints participate in the lookup. This is one reason to implement `acceptInput()` and provide meaningful class information, even if a processing is already wired directly in one application.

**Function dispatch.** `VipFunctionDispatcher<N>` in `VipFunctional.h` stores functions with a known number of arguments and selects them by argument type. Use an exact match when a handler is intended for a single type. Use a convertible match when handlers for a base QObject type or a convertible value type also apply. The archive uses this mechanism to find serializers. In a plugin, register extensions to a host-provided dispatcher in `load()`, when the extension becomes available to the application.

**Command-line options.** `VipCommandOptions::instance()` in `VipCommandOptions.h` provides the application’s option registry. Use `NoValue` for a flag and `ValueRequired` for an option such as a channel name. After parsing, use `count(name)` to check whether the option was supplied and `value(name)` to read its argument. A plugin that defines extra commands can advertise them through `hasExtraCommands()`. The application owns the command-line parsing sequence.

**Regions and annotations.** `VipCore.h` supplies archive operators for `VipShape`, `VipSceneModel` and `VipSceneModelList`. For exchanging annotations as text, `vipSceneModelListToJSON()` writes a list to a text stream and `vipSceneModelListFromJSON()` reads it from a byte array. A plugin can therefore archive an ROI with its session, or exchange scene models independently of the processing graph.

**Generated live data.** `VipSequentialGenerator` in `VipSequentialGenerator.h` accepts a callable with signature `VipAnyData(const VipAnyData& previous)` and a sampling interval in seconds. Use it to exercise a streaming pipeline without a hardware driver. Its sampling interval uses seconds while the timestamps carried by its samples use nanoseconds.

## When a pipeline produces no result

| Observation | What to check |
| --- | --- |
| A synchronous node has an input value but no output | Call `update()` on the leaf. Inspect its return value, `isEnabled()`, and each input’s `status()`. |
| Changing a property leaves the previous result on screen | A property change supplies configuration. Supply a new input or explicitly request a recalculation with `update(true)` if retained inputs are meaningful. |
| A multi-input node runs once and then waits | Under `AllInputs`, every input needs a fresh sample for the next update. Use a property for a parameter that is meant to stay constant. |
| A streaming preview lags or skips frames | Check input list type, list limits, pending work and processing time. A FIFO queue and a latest-frame preview have different requirements. |
| An asynchronous test occasionally reads the preceding result | Stop or bound the producer, wait for the consumer, then check its error and output timestamp. |
| A restored graph has nodes but a device produces no data | Check that the input path can be reopened and the connected ports resolve. Check plugin availability if the reader class itself is missing. |

## Optional integrations and examples

The installed SDK determines which additional device and processing classes are available. The basic archive, `SensorGain` and `RampReader` examples above require the ordinary C++/Qt Core library. Optional builds add HDF5 archiving, FFmpeg video I/O, Python operations and devices, or VTK data I/O and processing. Check the SDK build before including headers from these integrations.

| Example or reference | What to look for |
| --- | --- |
| [Archive tests](../src/Tests/Core/Archive/TestArchive.cpp) | XML roots, binary round trips, missing fields and error checks. |
| [Processing tests](../src/Tests/Core/ProcessingObject/TestProcessingObject.cpp) | Input freshness, queue limits, synchronous updates, worker completion and composed processings. |
| [StreamingCurvePipeline](../src/Examples/Gui/StreamingCurvePipeline/main.cpp) | Connect a live source to a curve display. |
| [StreamingMandelbrotPipeline](../src/Examples/Gui/StreamingMandelbrotPipeline/main.cpp) | Feed processing and display branches from a streaming image source. |
| [Temporal Mandelbrot reader](../src/Examples/Gui/TemporalMandelbrotPipeline/mandelbrot.h) | Implement a generated video with position-to-time mapping and timestamped output. |
| [VipCore sources](../src/Core) and [original Core guide](../docs/core.md) | Public declarations, implementations and further examples. |
