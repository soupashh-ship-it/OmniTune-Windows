using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;
using NAudio.CoreAudioApi;
using NAudio.CoreAudioApi.Interfaces;
using OmniTune.Core;

namespace OmniTune.Audio;

public enum FocusCallMode { Nothing, Duck, Pause }
public enum FocusAction { None, Pause, Resume, Duck, Unduck }
public sealed record FocusDeviceInfo(string Id, bool Personal);

/// <summary>
/// Pure decision state machine for AudioFocus (matches ShadeTube AudioFocus.cpp):
/// tracks preferred device, personal FormFactor (headphones/headset/handset/Bluetooth),
/// 3s Windows default-switch attribution window, 30-minute auto-resume guard,
/// userChangedPlayback cancellation, and communications ducking state.
/// </summary>
public sealed class AudioFocusRules
{
    public bool PauseOnLoss { get; set; } = true;
    public bool ResumeOnReturn { get; set; }
    public FocusCallMode Calls { get; set; } = FocusCallMode.Nothing;
    public long ResumeWindowMs { get; set; } = 30L * 60 * 1000;

    private const long SwitchWindowMs = 3000;

    private FocusDeviceInfo _default = new("", false);
    private string _preferred = "";
    private bool _preferredActive;
    private readonly Dictionary<string, bool> _personalById = new(StringComparer.OrdinalIgnoreCase);
    private string _previousInUse = "";
    private long _switchedAtMs;
    private string _pausedForId = "";
    private long _pausedAtMs;

    public string PausedForId => _pausedForId;
    public bool IsDucked { get; private set; }
    public bool IsPausedForCall { get; private set; }
    public bool FollowsDefault => string.IsNullOrEmpty(_preferred) || !_preferredActive;

    public static FocusCallMode ParseCallMode(string? value) => value switch
    {
        "duck" => FocusCallMode.Duck,
        "pause" => FocusCallMode.Pause,
        _ => FocusCallMode.Nothing
    };

    public string InUseDeviceId => FollowsDefault ? _default.Id : _preferred;

    public void Init(FocusDeviceInfo defaultDevice, string preferred, bool preferredActive)
    {
        Learn(defaultDevice);
        _default = defaultDevice;
        _preferred = preferred ?? "";
        _preferredActive = !string.IsNullOrEmpty(_preferred) && preferredActive;
    }

    public void SetPreferred(string preferred, bool active)
    {
        _preferred = preferred ?? "";
        _preferredActive = !string.IsNullOrEmpty(_preferred) && active;
    }

    public FocusAction OnDefaultChanged(FocusDeviceInfo newDefault, bool playing, bool paused, long nowMs)
    {
        Learn(newDefault);
        string before = InUseDeviceId;
        bool following = FollowsDefault;
        _default = newDefault;
        if (!following || string.Equals(before, newDefault.Id, StringComparison.OrdinalIgnoreCase))
            return FocusAction.None;

        _previousInUse = before;
        _switchedAtMs = nowMs;

        if (!string.IsNullOrEmpty(_pausedForId) && string.Equals(newDefault.Id, _pausedForId, StringComparison.OrdinalIgnoreCase))
            return Returned(newDefault.Id, paused, nowMs);

        // Moving away from headphones / headset / Bluetooth to room speakers pauses ("becoming noisy").
        // Plugging personal headphones in, or speaker -> anything, never pauses.
        if (IsPersonal(before) && !newDefault.Personal)
            return Lost(before, playing, nowMs);

        return FocusAction.None;
    }

    public FocusAction OnDeviceStateChanged(FocusDeviceInfo device, bool active, bool playing, bool paused, long nowMs)
    {
        Learn(device);
        string before = InUseDeviceId;
        if (!string.IsNullOrEmpty(_preferred) && string.Equals(device.Id, _preferred, StringComparison.OrdinalIgnoreCase))
            _preferredActive = active;

        if (!active)
        {
            bool wasOurs = string.Equals(device.Id, before, StringComparison.OrdinalIgnoreCase)
                || (string.Equals(device.Id, _previousInUse, StringComparison.OrdinalIgnoreCase) && nowMs - _switchedAtMs <= SwitchWindowMs);
            if (!wasOurs) return FocusAction.None;
            if (!string.IsNullOrEmpty(_pausedForId)) return FocusAction.None;
            return Lost(device.Id, playing, nowMs);
        }

        if (!string.IsNullOrEmpty(_pausedForId) && string.Equals(InUseDeviceId, _pausedForId, StringComparison.OrdinalIgnoreCase))
            return Returned(_pausedForId, paused, nowMs);

        return FocusAction.None;
    }

    public FocusAction OnCallStarted(bool playing)
    {
        switch (Calls)
        {
            case FocusCallMode.Duck:
                if (IsDucked) return FocusAction.None;
                IsDucked = true;
                return FocusAction.Duck;
            case FocusCallMode.Pause:
                if (!playing || IsPausedForCall) return FocusAction.None;
                IsPausedForCall = true;
                return FocusAction.Pause;
            default:
                return FocusAction.None;
        }
    }

    public FocusAction OnCallEnded(bool paused)
    {
        if (IsDucked)
        {
            IsDucked = false;
            return FocusAction.Unduck;
        }
        if (IsPausedForCall)
        {
            IsPausedForCall = false;
            return paused ? FocusAction.Resume : FocusAction.None;
        }
        return FocusAction.None;
    }

    public void NotifyUserChangedPlayback()
    {
        _pausedForId = "";
        IsPausedForCall = false;
    }

    private void Learn(FocusDeviceInfo d)
    {
        if (!string.IsNullOrEmpty(d.Id))
            _personalById[d.Id] = d.Personal;
    }

    private bool IsPersonal(string id) =>
        !string.IsNullOrEmpty(id) && _personalById.TryGetValue(id, out bool p) && p;

    private FocusAction Lost(string id, bool playing, long nowMs)
    {
        if (!PauseOnLoss || !playing || string.IsNullOrEmpty(id)) return FocusAction.None;
        _pausedForId = id;
        _pausedAtMs = nowMs;
        return FocusAction.Pause;
    }

    private FocusAction Returned(string id, bool paused, long nowMs)
    {
        if (string.IsNullOrEmpty(_pausedForId) || !string.Equals(_pausedForId, id, StringComparison.OrdinalIgnoreCase))
            return FocusAction.None;
        bool inTime = nowMs - _pausedAtMs <= ResumeWindowMs;
        _pausedForId = "";
        return ResumeOnReturn && paused && inTime ? FocusAction.Resume : FocusAction.None;
    }
}

/// <summary>
/// Event-driven COM MMDeviceEnumerator + IAudioSessionManager2 duck watcher on a dedicated MTA thread.
/// Eliminates polling delays and reacts immediately to headphone unplugs, Bluetooth drops,
/// custom OutputDeviceId removals, and Windows communications call duck/unduck notifications.
/// </summary>
internal sealed class AudioFocusWatcher : IDisposable
{
    public enum EventKind { Init, DefaultChanged, StateChanged, CallStarted, CallEnded }
    public sealed record FocusEvent(EventKind Kind, FocusDeviceInfo Device, bool Active);

    private readonly Action<FocusEvent> _onEvent;
    private readonly BlockingCollection<RawEvent> _queue = new();
    private readonly Thread _thread;
    private readonly object _settingsLock = new();
    private string _preferredId = "";
    private bool _optOutDucking;
    private bool _settingsDirty;
    private volatile bool _disposed;

    private sealed record RawEvent(EventKind Kind, string Id, bool Active);

    public AudioFocusWatcher(Action<FocusEvent> onEvent, string preferredDeviceId, bool optOutWindowsDucking)
    {
        _onEvent = onEvent;
        _preferredId = preferredDeviceId ?? "";
        _optOutDucking = optOutWindowsDucking;
        _thread = new Thread(WatcherThreadMain)
        {
            IsBackground = true,
            Name = "OmniTune-AudioFocusCom"
        };
        _thread.SetApartmentState(ApartmentState.MTA);
        _thread.Start();
    }

    public void UpdateSettings(string? preferredDeviceId, bool optOutWindowsDucking)
    {
        lock (_settingsLock)
        {
            string p = preferredDeviceId ?? "";
            if (p != _preferredId || _optOutDucking != optOutWindowsDucking)
            {
                _preferredId = p;
                _optOutDucking = optOutWindowsDucking;
                _settingsDirty = true;
            }
        }
        try { _queue.Add(new RawEvent(EventKind.Init, "", false)); } catch { }
    }

    private void WatcherThreadMain()
    {
        MMDeviceEnumerator? enumerator = null;
        EndpointNotificationClient? devClient = null;
        DuckNotificationClient? duckClient = null;
        IAudioSessionManager2Com? activeSessionMgr = null;
        IAudioSessionControl2Com? activeSessionCtl = null;
        string duckDeviceId = "";
        string lastDefaultId = "";
        var personalCache = new Dictionary<string, bool>(StringComparer.OrdinalIgnoreCase);

        bool IsPersonalEndpoint(MMDeviceEnumerator en, string id)
        {
            if (string.IsNullOrEmpty(id)) return false;
            if (personalCache.TryGetValue(id, out bool cached)) return cached;
            bool result = false;
            try
            {
                using var dev = en.GetDevice(id);
                var props = dev.Properties;
                // PKEY_AudioEndpoint_FormFactor = {1da5d803-d492-4edd-8c23-e0c0ffee7f0e}, pid 0
                var ffKey = new PropertyKey(new Guid("1da5d803-d492-4edd-8c23-e0c0ffee7f0e"), 0);
                if (props.Contains(ffKey))
                {
                    var val = props[ffKey].Value;
                    if (val != null)
                    {
                        uint ff = Convert.ToUInt32(val);
                        // EndpointFormFactor: Headphones=3, Headset=5, Handset=6
                        result = ff is 3 or 5 or 6;
                    }
                }
                if (!result)
                {
                    // PKEY_Device_EnumeratorName = {a45c254e-df1c-4efd-8020-67d146a850e0}, pid 24
                    var enumKey = new PropertyKey(new Guid("a45c254e-df1c-4efd-8020-67d146a850e0"), 24);
                    if (props.Contains(enumKey))
                    {
                        var ename = props[enumKey].Value?.ToString() ?? "";
                        result = ename.StartsWith("BTH", StringComparison.OrdinalIgnoreCase);
                    }
                }
            }
            catch { }
            personalCache[id] = result;
            return result;
        }

        bool IsDeviceActive(MMDeviceEnumerator en, string id)
        {
            if (string.IsNullOrEmpty(id)) return false;
            try
            {
                using var dev = en.GetDevice(id);
                return dev.State == DeviceState.Active;
            }
            catch { return false; }
        }

        string GetDefaultRenderId(MMDeviceEnumerator en)
        {
            try
            {
                return en.HasDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia)
                    ? en.GetDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia).ID
                    : "";
            }
            catch { return ""; }
        }

        void UnregisterDuck()
        {
            try
            {
                if (activeSessionMgr != null && duckClient != null)
                    activeSessionMgr.UnregisterDuckNotification(duckClient);
                if (activeSessionCtl != null)
                    activeSessionCtl.SetDuckingPreference(false);
            }
            catch { }
            if (activeSessionCtl != null) try { Marshal.ReleaseComObject(activeSessionCtl); } catch { }
            if (activeSessionMgr != null) try { Marshal.ReleaseComObject(activeSessionMgr); } catch { }
            activeSessionCtl = null;
            activeSessionMgr = null;
            duckDeviceId = "";
        }

        void RegisterDuck(MMDeviceEnumerator en, string targetDeviceId, bool optOut)
        {
            if (string.Equals(targetDeviceId, duckDeviceId, StringComparison.OrdinalIgnoreCase) && activeSessionMgr != null)
            {
                try { activeSessionCtl?.SetDuckingPreference(optOut); } catch { }
                return;
            }
            UnregisterDuck();
            if (string.IsNullOrEmpty(targetDeviceId) || duckClient == null) return;
            try
            {
                using var dev = en.GetDevice(targetDeviceId);
                var mgr = dev.AudioSessionManager;
                var mgrUnknown = Marshal.GetIUnknownForObject(mgr);
                try
                {
                    if (Marshal.QueryInterface(mgrUnknown, typeof(IAudioSessionManager2Com).GUID, out IntPtr mgrPtr) == 0 && mgrPtr != IntPtr.Zero)
                    {
                        activeSessionMgr = (IAudioSessionManager2Com)Marshal.GetObjectForIUnknown(mgrPtr);
                        Marshal.Release(mgrPtr);
                    }
                }
                finally { Marshal.Release(mgrUnknown); }

                if (activeSessionMgr == null) return;

                string? sessionInstanceId = null;
                try
                {
                    if (activeSessionMgr.GetAudioSessionControl(Guid.Empty, 0, out var ctlObj) == 0 && ctlObj is IAudioSessionControl2Com ctl2)
                    {
                        activeSessionCtl = ctl2;
                        activeSessionCtl.SetDuckingPreference(optOut);
                        activeSessionCtl.GetSessionInstanceIdentifier(out sessionInstanceId);
                    }
                }
                catch { }

                int hr = activeSessionMgr.RegisterDuckNotification(sessionInstanceId, duckClient);
                if (hr == 0)
                    duckDeviceId = targetDeviceId;
                else
                {
                    AppLogger.Warn("AudioFocus", $"RegisterDuckNotification unavailable (0x{hr:x8})");
                    UnregisterDuck();
                }
            }
            catch (Exception ex)
            {
                AppLogger.Warn("AudioFocus", $"Duck registration failed: {ex.Message}");
                UnregisterDuck();
            }
        }

        try
        {
            enumerator = new MMDeviceEnumerator();
            devClient = new EndpointNotificationClient(_queue);
            duckClient = new DuckNotificationClient(_queue);
            enumerator.RegisterEndpointNotificationCallback(devClient);

            string pref;
            bool opt;
            lock (_settingsLock)
            {
                _settingsDirty = false;
                pref = _preferredId;
                opt = _optOutDucking;
            }

            lastDefaultId = GetDefaultRenderId(enumerator);
            string InUse() => !string.IsNullOrEmpty(pref) && IsDeviceActive(enumerator, pref) ? pref : lastDefaultId;

            _onEvent(new FocusEvent(EventKind.Init, new FocusDeviceInfo(lastDefaultId, IsPersonalEndpoint(enumerator, lastDefaultId)), IsDeviceActive(enumerator, pref)));
            RegisterDuck(enumerator, InUse(), opt);

            while (!_disposed)
            {
                RawEvent ev;
                try { ev = _queue.Take(); }
                catch (InvalidOperationException) { break; }
                if (_disposed) break;

                bool resync = false;
                lock (_settingsLock)
                {
                    if (_settingsDirty)
                    {
                        _settingsDirty = false;
                        bool prefChanged = !string.Equals(pref, _preferredId, StringComparison.OrdinalIgnoreCase);
                        pref = _preferredId;
                        opt = _optOutDucking;
                        resync = true;
                        if (prefChanged)
                            _onEvent(new FocusEvent(EventKind.Init, new FocusDeviceInfo(lastDefaultId, IsPersonalEndpoint(enumerator, lastDefaultId)), IsDeviceActive(enumerator, pref)));
                    }
                }

                switch (ev.Kind)
                {
                    case EventKind.DefaultChanged:
                        if (!string.Equals(ev.Id, lastDefaultId, StringComparison.OrdinalIgnoreCase))
                        {
                            lastDefaultId = ev.Id;
                            _onEvent(new FocusEvent(EventKind.DefaultChanged, new FocusDeviceInfo(ev.Id, IsPersonalEndpoint(enumerator, ev.Id)), true));
                            resync = true;
                        }
                        break;
                    case EventKind.StateChanged:
                        personalCache.Remove(ev.Id);
                        _onEvent(new FocusEvent(EventKind.StateChanged, new FocusDeviceInfo(ev.Id, IsPersonalEndpoint(enumerator, ev.Id)), ev.Active));
                        if (string.Equals(ev.Id, pref, StringComparison.OrdinalIgnoreCase) || string.Equals(ev.Id, duckDeviceId, StringComparison.OrdinalIgnoreCase))
                            resync = true;
                        break;
                    case EventKind.CallStarted:
                        _onEvent(new FocusEvent(EventKind.CallStarted, new FocusDeviceInfo("", false), false));
                        break;
                    case EventKind.CallEnded:
                        _onEvent(new FocusEvent(EventKind.CallEnded, new FocusDeviceInfo("", false), false));
                        break;
                }

                if (resync)
                    RegisterDuck(enumerator, InUse(), opt);
            }
        }
        catch (Exception ex)
        {
            AppLogger.Warn("AudioFocus", $"AudioFocus watcher exited: {ex.Message}");
        }
        finally
        {
            UnregisterDuck();
            if (enumerator != null && devClient != null)
            {
                try { enumerator.UnregisterEndpointNotificationCallback(devClient); } catch { }
            }
            enumerator?.Dispose();
        }
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        _queue.CompleteAdding();
    }

    private sealed class EndpointNotificationClient(BlockingCollection<RawEvent> queue) : IMMNotificationClient
    {
        public void OnDeviceStateChanged(string deviceId, DeviceState newState)
        {
            if (!string.IsNullOrEmpty(deviceId))
                queue.TryAdd(new RawEvent(EventKind.StateChanged, deviceId, newState == DeviceState.Active));
        }
        public void OnDeviceAdded(string pwstrDeviceId) { }
        public void OnDeviceRemoved(string deviceId)
        {
            if (!string.IsNullOrEmpty(deviceId))
                queue.TryAdd(new RawEvent(EventKind.StateChanged, deviceId, false));
        }
        public void OnDefaultDeviceChanged(DataFlow flow, Role role, string defaultDeviceId)
        {
            if (flow == DataFlow.Render && role == Role.Multimedia)
                queue.TryAdd(new RawEvent(EventKind.DefaultChanged, defaultDeviceId ?? "", true));
        }
        public void OnPropertyValueChanged(string pwstrDeviceId, PropertyKey key) { }
    }

    private sealed class DuckNotificationClient(BlockingCollection<RawEvent> queue) : IAudioVolumeDuckNotificationCom
    {
        public int OnVolumeDuckNotification(string sessionID, uint countCommunicationSessions)
        {
            queue.TryAdd(new RawEvent(EventKind.CallStarted, "", false));
            return 0;
        }
        public int OnVolumeUnduckNotification(string sessionID)
        {
            queue.TryAdd(new RawEvent(EventKind.CallEnded, "", false));
            return 0;
        }
    }

    [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IMMDeviceCom { }

    [ComImport, Guid("C3B284D4-6D39-4359-B3CF-B56DDB3BB39C"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IAudioVolumeDuckNotificationCom
    {
        [PreserveSig]
        int OnVolumeDuckNotification([MarshalAs(UnmanagedType.LPWStr)] string sessionID, uint countCommunicationSessions);
        [PreserveSig]
        int OnVolumeUnduckNotification([MarshalAs(UnmanagedType.LPWStr)] string sessionID);
    }

    [ComImport, Guid("77AA99A0-1BD6-484F-8BC7-2C654C9A9B6F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IAudioSessionManager2Com
    {
        [PreserveSig]
        int GetAudioSessionControl([MarshalAs(UnmanagedType.LPStruct)] Guid AudioSessionGuid, uint StreamFlags, [MarshalAs(UnmanagedType.IUnknown)] out object SessionControl);
        [PreserveSig]
        int GetSimpleAudioVolume([MarshalAs(UnmanagedType.LPStruct)] Guid AudioSessionGuid, uint StreamFlags, [MarshalAs(UnmanagedType.IUnknown)] out object AudioVolume);
        [PreserveSig]
        int GetSessionEnumerator([MarshalAs(UnmanagedType.IUnknown)] out object SessionEnum);
        [PreserveSig]
        int RegisterSessionNotification([MarshalAs(UnmanagedType.IUnknown)] object SessionNotification);
        [PreserveSig]
        int UnregisterSessionNotification([MarshalAs(UnmanagedType.IUnknown)] object SessionNotification);
        [PreserveSig]
        int RegisterDuckNotification([MarshalAs(UnmanagedType.LPWStr)] string? sessionID, IAudioVolumeDuckNotificationCom duckNotification);
        [PreserveSig]
        int UnregisterDuckNotification(IAudioVolumeDuckNotificationCom duckNotification);
    }

    [ComImport, Guid("bfb7ff88-7239-4fc9-8fa2-07c950be9c6d"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IAudioSessionControl2Com
    {
        // IAudioSessionControl methods (vtable slots 3..11)
        [PreserveSig] int GetState(out int pRetVal);
        [PreserveSig] int GetDisplayName([MarshalAs(UnmanagedType.LPWStr)] out string pRetVal);
        [PreserveSig] int SetDisplayName([MarshalAs(UnmanagedType.LPWStr)] string Value, [MarshalAs(UnmanagedType.LPStruct)] Guid EventContext);
        [PreserveSig] int GetIconPath([MarshalAs(UnmanagedType.LPWStr)] out string pRetVal);
        [PreserveSig] int SetIconPath([MarshalAs(UnmanagedType.LPWStr)] string Value, [MarshalAs(UnmanagedType.LPStruct)] Guid EventContext);
        [PreserveSig] int GetGroupingParam(out Guid pRetVal);
        [PreserveSig] int SetGroupingParam([MarshalAs(UnmanagedType.LPStruct)] Guid Override, [MarshalAs(UnmanagedType.LPStruct)] Guid EventContext);
        [PreserveSig] int RegisterAudioSessionNotification([MarshalAs(UnmanagedType.IUnknown)] object NewNotifications);
        [PreserveSig] int UnregisterAudioSessionNotification([MarshalAs(UnmanagedType.IUnknown)] object NewNotifications);
        // IAudioSessionControl2 methods
        [PreserveSig] int GetSessionIdentifier([MarshalAs(UnmanagedType.LPWStr)] out string pRetVal);
        [PreserveSig] int GetSessionInstanceIdentifier([MarshalAs(UnmanagedType.LPWStr)] out string pRetVal);
        [PreserveSig] int GetProcessId(out uint pRetVal);
        [PreserveSig] int IsSystemSoundsSession();
        [PreserveSig] int SetDuckingPreference([MarshalAs(UnmanagedType.Bool)] bool optOut);
    }
}
