#pragma once

#include "MainWindow.g.h"

struct HubApp;
struct ExplorerRestartResult;

namespace winrt::PicoHub::implementation
{
    struct MainWindow : MainWindowT<MainWindow>
    {
        MainWindow();

    private:
        enum class StatusKind { Running, Off, Warning };

        struct ToolRuntimeState
        {
            bool enabled{};
            StatusKind kind{ StatusKind::Off };
            std::wstring statusText;
            bool showTaskbarHint{};
        };

        void InitializeTitleBar();
        void UpdateTitleBarVisuals();
        void UpdateTitleBarInsets();
        void UpdateNavigationIndicators(LRESULT status);
        void ShowInfoBar(winrt::Microsoft::UI::Xaml::Controls::InfoBarSeverity severity, std::wstring const& text,
                         std::function<void()> retry = {});
        winrt::Microsoft::UI::Xaml::Controls::Grid BuildPageHeader(std::wstring const& title, std::wstring const& subtitle,
                                                                    bool withRefreshButton);
        winrt::Microsoft::UI::Xaml::Controls::Grid BuildStatusLine(std::wstring const& text, StatusKind kind,
                                                                      std::wstring const& automationName);
        ToolRuntimeState GetToolRuntimeState(HubApp const& app, LRESULT status) const;
        int HomeColumns();
        void QueueShowPage(bool animate);
        winrt::Microsoft::UI::Xaml::Controls::Grid SettingRow(std::wstring const& label,
                                                              winrt::Microsoft::UI::Xaml::UIElement const& control);
        void AddCardEntranceAnimation(winrt::Microsoft::UI::Xaml::FrameworkElement const& card, int index) const;
        void RefreshCurrentPage();
        winrt::fire_and_forget RestartExplorerAsync(winrt::Microsoft::UI::Xaml::Controls::Button button);
        void SetRestartButtonVisualState(winrt::Microsoft::UI::Xaml::Controls::Button const& button, bool restarting);
        void AddExplorerCard(winrt::Microsoft::UI::Xaml::Controls::Panel const& body);
        void ShowPage(std::wstring const& id);
        void ShowHome();
        void ShowApp(HubApp const& app);
        void ShowAbout();
        winrt::fire_and_forget CheckUpdates(winrt::Microsoft::UI::Xaml::Controls::TextBlock status);
        winrt::Microsoft::UI::Xaml::UIElement EnabledSwitch(HubApp const& app);
        winrt::Microsoft::UI::Xaml::UIElement Setting(HubApp const& app, winrt::Windows::Data::Json::JsonObject const& item,
                                                      std::wstring const& current);
        std::wstring m_page;
        bool m_refreshing{ false };
        bool m_restartingExplorer{ false };
        bool m_reduceMotion{ false };
        bool m_resizing{ false };
        bool m_closed{ false };
        int m_homeColumns{ 0 };
        std::function<void()> m_infoBarRetry;
        winrt::Microsoft::UI::Xaml::Shapes::Ellipse m_picoStartDot{ nullptr };
        winrt::Microsoft::UI::Xaml::Shapes::Ellipse m_picoShotDot{ nullptr };
        winrt::Microsoft::UI::Xaml::Shapes::Ellipse m_picoTaskbarDot{ nullptr };
    };
}

namespace winrt::PicoHub::factory_implementation
{
    struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow>
    {
    };
}
