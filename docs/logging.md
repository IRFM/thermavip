# VipLogging library

The VipLogging library provides a few helper functions/macros to log information to the console, a file and/or the main Graphical Interface of Thermavip.

Use the `VIP_LOG_*` macros to report what your plugin is doing in Thermavip’s **Console** tool window. Use `vip_debug()` for an optional trace in the terminal that launched Thermavip. Include `<VipLogging.h>` to use all five macros.

## Report an event in Thermavip

| Macro | When to use it | Example |
| --- | --- | --- |
| `VIP_LOG_INFO()` | A normal event worth showing to the user | `VIP_LOG_INFO("Loaded ", frameCount, " frames");` |
| `VIP_LOG_WARNING()` | A problem the plugin can work around | `VIP_LOG_WARNING("Missing timestamps in ", fileName, ". Using frame numbers.");` |
| `VIP_LOG_ERROR()` | An operation failed | `VIP_LOG_ERROR("Could not open ", fileName);` |
| `VIP_LOG_DEBUG()` | Implementation details useful during development | `VIP_LOG_DEBUG("Decoder selected channel ", channel);` |

In the default SDK configuration, these macros join their comma-separated arguments in order. You can mix text, numbers, `QString` values and other types that Qt’s `QTextStream` can write. Supply spaces and punctuation inside the strings. For example, with `frameCount` equal to 12, the first call above produces the message `Loaded 12 frames`. The logger adds the severity, timestamp and line ending.

Logging an error only records the message. Your plugin decides how to handle the failure. For example, a file-opening function can log Qt’s reason and return the result to its caller.

```cpp
#include <QFile>
#include <VipLogging.h>

bool openForImport(QFile& file)
{
    if (!file.open(QIODevice::ReadOnly)) {
        VIP_LOG_ERROR("Could not open ", file.fileName(), ": ", file.errorString());
        return false;
    }

    VIP_LOG_INFO("Opened ", file.fileName(), " for import");
    return true;
}
```

Thermavip configures the shared logger. Plugin code can use these macros from the GUI thread or a worker thread. The logger queues entries and writes them on a dedicated thread. The application controls the output destinations, including the internal console and log file. In the Console toolbar, **Display selected outputs** lets users filter entries by severity.

## Choose where debug output goes

**For a debug entry in Thermavip’s Console**, use `VIP_LOG_DEBUG()`. Enable it when compiling the plugin by adding the following line to its `CMakeLists.txt` after the target is created. Replace `MyPlugin` with the plugin’s target name.

```cmake
target_compile_definitions(MyPlugin PRIVATE VIP_ENABLE_LOG_DEBUG)
```

Rebuild the plugin. In the Console, select **Display Debug info** to see these entries. If the plugin is compiled with `VIP_DISABLE_LOG`, all four `VIP_LOG_*` macros expand to nothing, including debug entries. Keep work that must always run outside logging arguments.

**For a trace in the launching terminal**, start Thermavip with `--debug` and use `vip_debug()`. This macro calls C’s `printf` on standard output when that runtime option is enabled. Use a format string, match each placeholder to its argument, and add `\n` to end the line.

```cpp
#include <VipLogging.h>

void traceFrame(int frameIndex)
{
    vip_debug("Decoder reached frame %d\n", frameIndex);
}
```

The two switches are independent. `--debug` enables terminal traces for an already-built plugin. `VIP_ENABLE_LOG_DEBUG` controls which debug entries the plugin compiles into the application log.

## Source reference

Thermavip `audit-remediation`, revision `81363ac72c` · [Logging macros](../src/Logging/VipLogging.h) · [Terminal trace macro](../src/VipConfig.h) · [Existing logging guide and console screenshot](../docs/logging.md)
