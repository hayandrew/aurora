import Foundation
import UIKit
import NetworkExtension
import Capacitor
import Darwin

@objc(AuroraNativePlugin)
public class AuroraNativePlugin: CAPPlugin, CAPBridgedPlugin {
    public let identifier = "AuroraNativePlugin"
    public let jsName = "AuroraNative"
    public let pluginMethods: [CAPPluginMethod] = [
        CAPPluginMethod(name: "discoverPanels", returnType: CAPPluginReturnPromise),
        CAPPluginMethod(name: "connectToSetupAp", returnType: CAPPluginReturnPromise),
        CAPPluginMethod(name: "disconnectSetupAp", returnType: CAPPluginReturnPromise),
        CAPPluginMethod(name: "openWifiSettings", returnType: CAPPluginReturnPromise)
    ]

    private var activeScanner: BonjourPanelScanner?
    private var joinedHotspotSsids = Set<String>()

    @objc func discoverPanels(_ call: CAPPluginCall) {
        let timeoutMs = min(max(call.getInt("timeoutMs") ?? 2600, 800), 8000)
        DispatchQueue.main.async {
            self.activeScanner?.cancel()
            let scanner = BonjourPanelScanner(timeoutSeconds: Double(timeoutMs) / 1000.0) { [weak self] panels in
                self?.activeScanner = nil
                call.resolve(["panels": panels])
            }
            self.activeScanner = scanner
            scanner.start()
        }
    }

    @objc func connectToSetupAp(_ call: CAPPluginCall) {
        let exactSsid = call.getString("ssid")?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        let ssidPrefix = call.getString("ssidPrefix")?.trimmingCharacters(in: .whitespacesAndNewlines) ?? "Aurora-Setup"

        let config: NEHotspotConfiguration
        let trackedKey: String
        if !exactSsid.isEmpty {
            config = NEHotspotConfiguration(ssid: exactSsid)
            trackedKey = exactSsid
        } else {
            config = NEHotspotConfiguration(ssidPrefix: ssidPrefix.isEmpty ? "Aurora-Setup" : ssidPrefix)
            trackedKey = ssidPrefix.isEmpty ? "Aurora-Setup" : ssidPrefix
        }
        config.joinOnce = true

        NEHotspotConfigurationManager.shared.apply(config) { [weak self] error in
            if let nsErr = error as NSError? {
                if nsErr.domain == NEHotspotConfigurationErrorDomain &&
                    nsErr.code == NEHotspotConfigurationError.alreadyAssociated.rawValue {
                    self?.joinedHotspotSsids.insert(trackedKey)
                    call.resolve(["connected": true])
                    return
                }
                call.resolve([
                    "connected": false,
                    "error": nsErr.localizedDescription
                ])
                return
            }
            self?.joinedHotspotSsids.insert(trackedKey)
            call.resolve(["connected": true])
        }
    }

    @objc func disconnectSetupAp(_ call: CAPPluginCall) {
        let manager = NEHotspotConfigurationManager.shared
        for key in joinedHotspotSsids {
            manager.removeConfiguration(forSSID: key)
        }
        joinedHotspotSsids.removeAll()

        manager.getConfiguredSSIDs { ssids in
            for ssid in ssids where ssid.lowercased().hasPrefix("aurora-setup") {
                manager.removeConfiguration(forSSID: ssid)
            }
            call.resolve(["disconnected": true])
        }
    }

    @objc func openWifiSettings(_ call: CAPPluginCall) {
        DispatchQueue.main.async {
            if let url = URL(string: UIApplication.openSettingsURLString),
               UIApplication.shared.canOpenURL(url) {
                UIApplication.shared.open(url, options: [:]) { ok in
                    call.resolve(["opened": ok])
                }
            } else {
                call.resolve(["opened": false])
            }
        }
    }
}

private final class BonjourPanelScanner: NSObject, NetServiceBrowserDelegate, NetServiceDelegate {
    private let auroraBrowser = NetServiceBrowser()
    private let httpBrowser = NetServiceBrowser()
    private var services = [NetService]()
    private var discovered = [String: [String: Any]]()
    private var timer: Timer?
    private let timeoutSeconds: TimeInterval
    private var completion: (([[String: Any]]) -> Void)?

    init(timeoutSeconds: TimeInterval, completion: @escaping ([[String: Any]]) -> Void) {
        self.timeoutSeconds = timeoutSeconds
        self.completion = completion
        super.init()
        auroraBrowser.delegate = self
        httpBrowser.delegate = self
    }

    func start() {
        auroraBrowser.searchForServices(ofType: "_aurora._tcp.", inDomain: "local.")
        httpBrowser.searchForServices(ofType: "_http._tcp.", inDomain: "local.")
        timer = Timer.scheduledTimer(withTimeInterval: timeoutSeconds, repeats: false) { [weak self] _ in
            self?.finish()
        }
    }

    func cancel() {
        timer?.invalidate()
        timer = nil
        completion = nil
        stopBrowsers()
    }

    private func stopBrowsers() {
        auroraBrowser.stop()
        httpBrowser.stop()
        for svc in services {
            svc.stop()
            svc.delegate = nil
        }
        services.removeAll()
    }

    private func finish() {
        timer?.invalidate()
        timer = nil
        stopBrowsers()
        let cb = completion
        completion = nil
        cb?(Array(discovered.values))
    }

    func netServiceBrowser(_ browser: NetServiceBrowser, didFind service: NetService, moreComing: Bool) {
        let isAuroraType = service.type.lowercased().contains("_aurora.")
        let nameLooksAurora = service.name.lowercased().contains("aurora")
        if !isAuroraType && !nameLooksAurora {
            return
        }
        services.append(service)
        service.delegate = self
        service.resolve(withTimeout: 1.6)
    }

    func netServiceDidResolveAddress(_ sender: NetService) {
        let host = (sender.hostName ?? "").trimmingCharacters(in: CharacterSet(charactersIn: "."))
        let isAuroraType = sender.type.lowercased().contains("_aurora.")
        if !isAuroraType &&
            !sender.name.lowercased().contains("aurora") &&
            !host.lowercased().contains("aurora") {
            return
        }

        let ipv4 = extractIPv4(from: sender.addresses)
        let key = !ipv4.isEmpty ? ipv4 : (!host.isEmpty ? host.lowercased() : sender.name.lowercased())
        if key.isEmpty { return }

        var entry = discovered[key] ?? [String: Any]()
        entry["name"] = sender.name
        if !host.isEmpty { entry["hostname"] = host }
        if !ipv4.isEmpty { entry["ip"] = ipv4 }
        if sender.port > 0 { entry["port"] = sender.port }

        if let txtData = sender.txtRecordData() {
            let txtDict = NetService.dictionary(fromTXTRecord: txtData)
            if let idData = txtDict["id"], let idStr = String(data: idData, encoding: .utf8), !idStr.isEmpty {
                entry["deviceId"] = idStr
            }
            if let nameData = txtDict["name"], let nameStr = String(data: nameData, encoding: .utf8), !nameStr.isEmpty {
                entry["panelName"] = nameStr
            }
            if let chipData = txtDict["chip"], let chipStr = String(data: chipData, encoding: .utf8), !chipStr.isEmpty {
                entry["chip"] = chipStr
            }
        }

        discovered[key] = entry
    }

    private func extractIPv4(from addresses: [Data]?) -> String {
        guard let addresses = addresses else { return "" }
        for addrData in addresses where addrData.count >= MemoryLayout<sockaddr_in>.size {
            let ip: String? = addrData.withUnsafeBytes { rawBuf in
                guard let base = rawBuf.baseAddress else { return nil }
                let family = base.assumingMemoryBound(to: sockaddr.self).pointee.sa_family
                guard family == sa_family_t(AF_INET) else { return nil }
                var sin = base.assumingMemoryBound(to: sockaddr_in.self).pointee
                var buf = [CChar](repeating: 0, count: Int(INET_ADDRSTRLEN))
                guard inet_ntop(AF_INET, &sin.sin_addr, &buf, socklen_t(INET_ADDRSTRLEN)) != nil else {
                    return nil
                }
                return String(cString: buf)
            }
            if let ip = ip, !ip.isEmpty, ip != "0.0.0.0", !ip.hasPrefix("127.") {
                return ip
            }
        }
        return ""
    }
}
