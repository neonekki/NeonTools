#pragma once

#include "MainWindow.g.h"

struct HubApp;

namespace winrt::PicoHub::implementation
{
    struct MainWindow : MainWindowT<MainWindow>
    {
        MainWindow();

    private:
        void ShowPage(std::wstring const& id);
        void ShowHome();
        void ShowApp(HubApp const& app);
        void ShowAbout();
        winrt::fire_and_forget CheckUpdates(winrt::Microsoft::UI::Xaml::Controls::TextBlock status);
        winrt::Microsoft::UI::Xaml::UIElement EnabledSwitch(HubApp const& app);
        winrt::Microsoft::UI::Xaml::UIElement Setting(HubApp const& app, winrt::Windows::Data::Json::JsonObject const& item,
                                                      std::wstring const& current);
        std::wstring m_page;
    };
}

namespace winrt::PicoHub::factory_implementation
{
    struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow>
    {
    };
}
