# Costa Vermelha 3D — APK de teste 1.0

Invólucro Android WebView para testar a abertura e o áudio da introdução. O HTML completo e atual foi copiado sem alterações de `deliverables/Costa-Dourada-3D-Porta-Interior-Animacao-Refinada.html` para `app/src/main/assets/index.html` e também preservado em `deliverables/Costa-Vermelha-3D-APK-Test-v1-HTML.html`.

A permissão de autoplay de áudio está habilitada via `WebSettings.setMediaPlaybackRequiresUserGesture(false)`. O APK precisa ser testado num aparelho Android para confirmar o comportamento real.

Build request: debug APK for device testing; the HTML snapshot remains byte-identical to the saved project version.

SDK setup updated to android-actions/setup-android v4 with explicit platform-tools; regenerate test build.
