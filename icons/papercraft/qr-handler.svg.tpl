<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512" viewBox="0 0 512 512">
  <title>QR Handler</title>
  <desc>A QR code printed on a card seen from the front: three finder squares in the main color and data dots in ink on a pale card, crossed by a scan line in the highlight, each piece with a hard shadow.</desc>
  <defs>
    <linearGradient id="main" x1="0" y1="0" x2="1" y2="1">
      <stop stop-color="{{ icon_main }}"/>
      <stop offset="1" stop-color="{{ icon_main_end }}"/>
    </linearGradient>
  </defs>
  <g transform="translate(256 256) scale(1.2) translate(-256 -256)">
    <!-- The card; one hard shadow, as Image Viewer's print. -->
    <rect x="88" y="88" width="336" height="336" rx="24" fill="{{ icon_shadow }}" transform="translate(0 8)"/>
    <rect x="88" y="88" width="336" height="336" rx="24" fill="{{ icon_paper }}"/>
    <!-- The code: three finders and the data between them. -->
    <rect x="124" y="124" width="96" height="96" rx="16" fill="url(#main)"/>
    <rect x="144" y="144" width="56" height="56" rx="6" fill="{{ icon_paper }}"/>
    <rect x="156" y="156" width="32" height="32" rx="4" fill="{{ icon_ink }}"/>
    <rect x="292" y="124" width="96" height="96" rx="16" fill="url(#main)"/>
    <rect x="312" y="144" width="56" height="56" rx="6" fill="{{ icon_paper }}"/>
    <rect x="324" y="156" width="32" height="32" rx="4" fill="{{ icon_ink }}"/>
    <rect x="124" y="292" width="96" height="96" rx="16" fill="url(#main)"/>
    <rect x="144" y="312" width="56" height="56" rx="6" fill="{{ icon_paper }}"/>
    <rect x="156" y="324" width="32" height="32" rx="4" fill="{{ icon_ink }}"/>
    <path fill="{{ icon_ink }}" d="M220 124h24v24h-24zM268 124h24v24h-24zM220 148h24v24h-24zM244 148h24v24h-24zM244 172h24v24h-24zM220 196h24v24h-24zM268 196h24v24h-24zM124 220h24v24h-24zM172 220h24v24h-24zM196 220h24v24h-24zM268 220h24v24h-24zM316 220h24v24h-24zM340 220h24v24h-24zM148 244h24v24h-24zM220 244h24v24h-24zM244 244h24v24h-24zM292 244h24v24h-24zM364 244h24v24h-24zM124 268h24v24h-24zM148 268h24v24h-24zM196 268h24v24h-24zM244 268h24v24h-24zM268 268h24v24h-24zM316 268h24v24h-24zM364 268h24v24h-24zM220 292h24v24h-24zM268 292h24v24h-24zM316 292h24v24h-24zM340 292h24v24h-24zM244 316h24v24h-24zM268 316h24v24h-24zM340 316h24v24h-24zM220 340h24v24h-24zM292 340h24v24h-24zM340 340h24v24h-24zM364 340h24v24h-24zM220 364h24v24h-24zM244 364h24v24h-24zM292 364h24v24h-24zM340 364h24v24h-24z"/>
    <!-- The scan line, raised off the card and running past its edges. -->
    <rect x="76" y="242" width="360" height="28" rx="14" fill="{{ icon_shadow }}" transform="translate(0 6)"/>
    <rect x="76" y="242" width="360" height="28" rx="14" fill="{{ icon_mark }}"/>
  </g>
</svg>
