package com.andyhay.aurora;

import android.content.Context;
import android.content.Intent;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;
import android.net.nsd.NsdManager;
import android.net.nsd.NsdServiceInfo;
import android.net.wifi.WifiManager;
import android.net.wifi.WifiNetworkSpecifier;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.PatternMatcher;
import android.provider.Settings;
import androidx.annotation.NonNull;
import com.getcapacitor.JSArray;
import com.getcapacitor.JSObject;
import com.getcapacitor.Plugin;
import com.getcapacitor.PluginCall;
import com.getcapacitor.PluginMethod;
import com.getcapacitor.annotation.CapacitorPlugin;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;
import java.util.Queue;

@CapacitorPlugin(name = "AuroraNative")
public class AuroraNativePlugin extends Plugin {

    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private ConnectivityManager.NetworkCallback activeApCallback;

    @PluginMethod
    public void discoverPanels(final PluginCall call) {
        int rawTimeout = call.getInt("timeoutMs", 2600);
        final int timeoutMs = Math.max(800, Math.min(rawTimeout, 8000));

        final Context ctx = getContext().getApplicationContext();
        final NsdManager nsdManager = (NsdManager) ctx.getSystemService(Context.NSD_SERVICE);
        if (nsdManager == null) {
            JSObject empty = new JSObject();
            empty.put("panels", new JSArray());
            call.resolve(empty);
            return;
        }

        WifiManager wifiManager = (WifiManager) ctx.getSystemService(Context.WIFI_SERVICE);
        final WifiManager.MulticastLock multicastLock;
        if (wifiManager != null) {
            multicastLock = wifiManager.createMulticastLock("aurora_mdns_lock");
            multicastLock.setReferenceCounted(false);
            try {
                multicastLock.acquire();
            } catch (Exception ignored) {}
        } else {
            multicastLock = null;
        }

        final Map<String, JSObject> discovered = new LinkedHashMap<>();
        final Queue<NsdServiceInfo> resolveQueue = new ArrayDeque<>();
        final boolean[] resolving = { false };
        final boolean[] finished = { false };

        final Runnable[] pumpResolve = new Runnable[1];
        pumpResolve[0] = () -> {
            final NsdServiceInfo next;
            synchronized (resolveQueue) {
                if (finished[0] || resolving[0] || resolveQueue.isEmpty()) {
                    return;
                }
                resolving[0] = true;
                next = resolveQueue.poll();
            }
            if (next == null) {
                synchronized (resolveQueue) {
                    resolving[0] = false;
                }
                return;
            }

            try {
                nsdManager.resolveService(
                    next,
                    new NsdManager.ResolveListener() {
                        @Override
                        public void onResolveFailed(NsdServiceInfo serviceInfo, int errorCode) {
                            synchronized (resolveQueue) {
                                resolving[0] = false;
                            }
                            mainHandler.post(pumpResolve[0]);
                        }

                        @Override
                        public void onServiceResolved(NsdServiceInfo info) {
                            recordResolvedService(info, discovered);
                            synchronized (resolveQueue) {
                                resolving[0] = false;
                            }
                            mainHandler.post(pumpResolve[0]);
                        }
                    }
                );
            } catch (Exception ex) {
                synchronized (resolveQueue) {
                    resolving[0] = false;
                }
                mainHandler.post(pumpResolve[0]);
            }
        };

        final NsdManager.DiscoveryListener auroraListener = createDiscoveryListener(
            true,
            resolveQueue,
            pumpResolve[0]
        );
        final NsdManager.DiscoveryListener httpListener = createDiscoveryListener(
            false,
            resolveQueue,
            pumpResolve[0]
        );

        try {
            nsdManager.discoverServices("_aurora._tcp.", NsdManager.PROTOCOL_DNS_SD, auroraListener);
        } catch (Exception ignored) {}

        try {
            nsdManager.discoverServices("_http._tcp.", NsdManager.PROTOCOL_DNS_SD, httpListener);
        } catch (Exception ignored) {}

        mainHandler.postDelayed(
            () -> {
                synchronized (resolveQueue) {
                    finished[0] = true;
                    resolveQueue.clear();
                }
                try {
                    nsdManager.stopServiceDiscovery(auroraListener);
                } catch (Exception ignored) {}
                try {
                    nsdManager.stopServiceDiscovery(httpListener);
                } catch (Exception ignored) {}
                if (multicastLock != null && multicastLock.isHeld()) {
                    try {
                        multicastLock.release();
                    } catch (Exception ignored) {}
                }

                JSArray list = new JSArray();
                synchronized (discovered) {
                    for (JSObject item : discovered.values()) {
                        list.put(item);
                    }
                }
                JSObject result = new JSObject();
                result.put("panels", list);
                call.resolve(result);
            },
            timeoutMs
        );
    }

    private NsdManager.DiscoveryListener createDiscoveryListener(
        final boolean isAuroraService,
        final Queue<NsdServiceInfo> resolveQueue,
        final Runnable pumpResolve
    ) {
        return new NsdManager.DiscoveryListener() {
            @Override
            public void onStartDiscoveryFailed(String serviceType, int errorCode) {}

            @Override
            public void onStopDiscoveryFailed(String serviceType, int errorCode) {}

            @Override
            public void onDiscoveryStarted(String serviceType) {}

            @Override
            public void onDiscoveryStopped(String serviceType) {}

            @Override
            public void onServiceFound(NsdServiceInfo serviceInfo) {
                String name = serviceInfo.getServiceName() != null ? serviceInfo.getServiceName() : "";
                if (!isAuroraService && !name.toLowerCase(Locale.US).contains("aurora")) {
                    return;
                }
                synchronized (resolveQueue) {
                    resolveQueue.offer(serviceInfo);
                }
                mainHandler.post(pumpResolve);
            }

            @Override
            public void onServiceLost(NsdServiceInfo serviceInfo) {}
        };
    }

    private void recordResolvedService(NsdServiceInfo info, Map<String, JSObject> discovered) {
        InetAddress hostAddr = info.getHost();
        if (!(hostAddr instanceof Inet4Address)) {
            return;
        }
        String ip = hostAddr.getHostAddress();
        if (ip == null || ip.isEmpty() || "0.0.0.0".equals(ip) || ip.startsWith("127.")) {
            return;
        }

        String svcName = info.getServiceName() != null ? info.getServiceName() : "";
        String svcType = info.getServiceType() != null ? info.getServiceType().toLowerCase(Locale.US) : "";
        boolean isAuroraType = svcType.contains("_aurora");
        if (!isAuroraType && !svcName.toLowerCase(Locale.US).contains("aurora")) {
            return;
        }

        synchronized (discovered) {
            JSObject entry = discovered.containsKey(ip) ? discovered.get(ip) : new JSObject();
            entry.put("ip", ip);
            entry.put("name", svcName);
            if (info.getPort() > 0) {
                entry.put("port", info.getPort());
            }
            if (!svcName.isEmpty() && !svcName.contains(" ")) {
                String h = svcName.toLowerCase(Locale.US);
                entry.put("hostname", h.endsWith(".local") ? h : (h + ".local"));
            }

            Map<String, byte[]> attrs = info.getAttributes();
            if (attrs != null) {
                putTxtAttr(attrs, "id", "deviceId", entry);
                putTxtAttr(attrs, "name", "panelName", entry);
                putTxtAttr(attrs, "chip", "chip", entry);
            }
            discovered.put(ip, entry);
        }
    }

    private void putTxtAttr(Map<String, byte[]> attrs, String rawKey, String jsKey, JSObject target) {
        byte[] raw = attrs.get(rawKey);
        if (raw != null && raw.length > 0) {
            String val = new String(raw, StandardCharsets.UTF_8).trim();
            if (!val.isEmpty()) {
                target.put(jsKey, val);
            }
        }
    }

    @PluginMethod
    public void connectToSetupAp(final PluginCall call) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) {
            JSObject res = new JSObject();
            res.put("connected", false);
            res.put("error", "Automatic hotspot join requires Android 10+. Join Aurora-Setup in Wi-Fi Settings.");
            call.resolve(res);
            return;
        }

        String exactSsid = call.getString("ssid", "").trim();
        String ssidPrefix = call.getString("ssidPrefix", "Aurora-Setup").trim();
        if (ssidPrefix.isEmpty()) {
            ssidPrefix = "Aurora-Setup";
        }

        final ConnectivityManager cm = (ConnectivityManager) getContext()
            .getApplicationContext()
            .getSystemService(Context.CONNECTIVITY_SERVICE);
        if (cm == null) {
            JSObject res = new JSObject();
            res.put("connected", false);
            res.put("error", "Connectivity service unavailable");
            call.resolve(res);
            return;
        }

        releaseActiveApBinding(cm);

        WifiNetworkSpecifier.Builder specBuilder = new WifiNetworkSpecifier.Builder();
        if (!exactSsid.isEmpty()) {
            specBuilder.setSsid(exactSsid);
        } else {
            specBuilder.setSsidPattern(new PatternMatcher(ssidPrefix, PatternMatcher.PATTERN_PREFIX));
        }

        NetworkRequest request = new NetworkRequest.Builder()
            .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
            .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
            .setNetworkSpecifier(specBuilder.build())
            .build();

        final boolean[] resolved = { false };
        ConnectivityManager.NetworkCallback callback = new ConnectivityManager.NetworkCallback() {
            @Override
            public void onAvailable(@NonNull Network network) {
                cm.bindProcessToNetwork(network);
                synchronized (resolved) {
                    if (resolved[0]) return;
                    resolved[0] = true;
                }
                JSObject res = new JSObject();
                res.put("connected", true);
                call.resolve(res);
            }

            @Override
            public void onUnavailable() {
                synchronized (resolved) {
                    if (resolved[0]) return;
                    resolved[0] = true;
                }
                activeApCallback = null;
                JSObject res = new JSObject();
                res.put("connected", false);
                res.put("error", "Could not connect to Aurora-Setup hotspot");
                call.resolve(res);
            }

            @Override
            public void onLost(@NonNull Network network) {
                cm.bindProcessToNetwork(null);
            }
        };

        activeApCallback = callback;
        try {
            cm.requestNetwork(request, callback, 25000);
        } catch (Exception ex) {
            activeApCallback = null;
            JSObject res = new JSObject();
            res.put("connected", false);
            res.put("error", ex.getMessage() != null ? ex.getMessage() : "Hotspot request failed");
            call.resolve(res);
        }
    }

    @PluginMethod
    public void disconnectSetupAp(final PluginCall call) {
        ConnectivityManager cm = (ConnectivityManager) getContext()
            .getApplicationContext()
            .getSystemService(Context.CONNECTIVITY_SERVICE);
        if (cm != null) {
            releaseActiveApBinding(cm);
        }
        JSObject res = new JSObject();
        res.put("disconnected", true);
        call.resolve(res);
    }

    private void releaseActiveApBinding(ConnectivityManager cm) {
        try {
            cm.bindProcessToNetwork(null);
        } catch (Exception ignored) {}
        if (activeApCallback != null) {
            try {
                cm.unregisterNetworkCallback(activeApCallback);
            } catch (Exception ignored) {}
            activeApCallback = null;
        }
    }

    @PluginMethod
    public void openWifiSettings(final PluginCall call) {
        boolean opened = false;
        try {
            Intent intent = new Intent(Settings.ACTION_WIFI_SETTINGS);
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            getContext().startActivity(intent);
            opened = true;
        } catch (Exception ex) {
            try {
                Intent fallback = new Intent(Settings.ACTION_SETTINGS);
                fallback.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                getContext().startActivity(fallback);
                opened = true;
            } catch (Exception ignored) {}
        }
        JSObject res = new JSObject();
        res.put("opened", opened);
        call.resolve(res);
    }

    @Override
    protected void handleOnDestroy() {
        ConnectivityManager cm = (ConnectivityManager) getContext()
            .getApplicationContext()
            .getSystemService(Context.CONNECTIVITY_SERVICE);
        if (cm != null) {
            releaseActiveApBinding(cm);
        }
        super.handleOnDestroy();
    }
}
