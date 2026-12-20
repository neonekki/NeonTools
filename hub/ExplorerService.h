#pragma once

#include <string>

struct ExplorerRestartResult
{
    bool ok{};
    std::wstring message;
};

class ExplorerService
{
public:
    static ExplorerRestartResult RestartForCurrentSession();
};
