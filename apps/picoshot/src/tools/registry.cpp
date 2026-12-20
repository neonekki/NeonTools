// The tool registry. A new tool is one file plus one line in kTools.
#include "tools/tool.h"
#include "tools/effect.h"

extern const ITool* const kPenTool;
extern const ITool* const kRectTool;
extern const ITool* const kArrowTool;
extern const ITool* const kTextTool;
extern const ITool* const kBlurTool;

void TextInit(const wchar_t* face);
void TextShutdown();

// Toolbar order.
static const ITool* const* const kTools[] = { &kPenTool, &kRectTool, &kArrowTool, &kTextTool, &kBlurTool };
static const int kCount = sizeof(kTools) / sizeof(kTools[0]);

const ITool* ToolById(int id)
{
    for (int i = 0; i < kCount; i++)
        if ((*kTools[i])->Id() == id) return *kTools[i];
    return nullptr;
}

int ToolCount()
{
    return kCount;
}

const ITool* ToolAt(int i)
{
    return i >= 0 && i < kCount ? *kTools[i] : nullptr;
}

void ToolsInit(const Settings* s)
{
    TextInit(s->font);
}

void ToolsShutdown()
{
    TextShutdown();
    EffectReset();
}
