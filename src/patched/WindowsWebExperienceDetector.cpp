#include "stdafx.h"
#include "WindowsWebExperienceDetector.h"
#ifndef DISABLE_WINDOWS_WEB_EXPERIENCE_DETECTOR
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Management.Deployment.h>
#include <winrt/Windows.Storage.h>
#pragma comment(lib, "RuntimeObject.lib")
#endif
#include "TrafficMonitor.h"

bool WindowsWebExperienceDetector::IsDetected() noexcept
{
#ifndef DISABLE_WINDOWS_WEB_EXPERIENCE_DETECTOR
    //注意：这个函数是noexcept的，WinRT抛出的异常如果不在函数内部捕获，会直接终止整个进程（0xc0000409）。
    //在没有安装“小组件”（MicrosoftWindows.Client.WebExperience）的Windows11上，
    //FindPackagesForUser会抛出异常，导致打开“显示任务栏窗口”时程序直接退出。
    try
    {
        if (theApp.m_win_version.IsWindows11OrLater())
        {
            auto manager = winrt::Windows::Management::Deployment::PackageManager{};
            auto packages = manager.FindPackagesForUser(
                {},
                winrt::hstring{ L"MicrosoftWindows.Client.WebExperience" },
                winrt::hstring{
                    L"CN=Microsoft Windows, O=Microsoft Corporation, L=Redmond, S=Washington, C=US" });
            auto result = packages.First().HasCurrent();
            return result;
        }
    }
    catch (...)
    {
        return false;
    }
#endif
    return false;
}
