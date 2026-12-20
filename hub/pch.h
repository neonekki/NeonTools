#pragma once

#include <windows.h>
#include <shellapi.h>
#include <unknwn.h>
#undef GetCurrentTime  // windows.h macro; collides with a WinUI method
#include <string>
#include <vector>
#include <functional>
#include <memory>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Microsoft.UI.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Windowing.h>

#include "MainWindow.h"
