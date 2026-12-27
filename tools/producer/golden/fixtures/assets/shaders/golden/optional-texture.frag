uniform sampler2D g_Texture0;
uniform sampler2D g_Texture1; // {"combo":"OVERLAY"}
varying vec2 v_Uv;

void main() {
#if OVERLAY
    gl_FragColor = texSample2D(g_Texture1, v_Uv);
#else
    gl_FragColor = texSample2D(g_Texture0, v_Uv);
#endif
}
