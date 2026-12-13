package com.andyhay.aurora;

import android.os.Bundle;
import com.getcapacitor.BridgeActivity;

public class MainActivity extends BridgeActivity {

    @Override
    public void onCreate(Bundle savedInstanceState) {
        registerPlugin(AuroraNativePlugin.class);
        super.onCreate(savedInstanceState);
    }
}
