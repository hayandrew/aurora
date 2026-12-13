import UIKit
import Capacitor

class AuroraViewController: CAPBridgeViewController {
    override open func capacitorDidLoad() {
        super.capacitorDidLoad()
        bridge?.registerPluginInstance(AuroraNativePlugin())
    }
}
