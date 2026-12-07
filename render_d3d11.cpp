#include "app.h"
static ComPtr<ID3D11SamplerState> smp;
static ComPtr<ID3D11Buffer> cb;            // uv crop scale (decoder textures are padded)
// Ambient copies can render at a lower resolution; they are blurred anyway.
static ComPtr<ID3D11Texture2D> ambTex;
static ComPtr<ID3D11ShaderResourceView> ambSrv;
static ComPtr<ID3D11RenderTargetView> ambRtv;
static int ambW, ambH;
[[noreturn]] static void die(const char* m) { MessageBoxA(0, m, "VYKRON", MB_ICONERROR); ExitProcess(1); }

// ================= D3D11 =================
void make_rtv() {
  ComPtr<ID3D11Texture2D> bb;
  sc->GetBuffer(0, IID_PPV_ARGS(&bb));
  dev->CreateRenderTargetView(bb.Get(), 0, &rtv);
}

void init_d3d() {
  DXGI_SWAP_CHAIN_DESC d{};
  d.BufferCount = 2; d.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; d.OutputWindow = hvideo;
  d.SampleDesc.Count = 1; d.Windowed = TRUE; d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
  if (FAILED(D3D11CreateDeviceAndSwapChain(0, D3D_DRIVER_TYPE_HARDWARE, 0,
                                           D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                           0, 0, D3D11_SDK_VERSION, &d, &sc, &dev, 0, &cx)))
    die("VYKRON could not initialize Direct3D 11.\n\nUpdate the graphics driver and make sure DirectX 11 is available.");
  ComPtr<ID3D11Multithread> mt;  // FFmpeg decoder threads and our render thread share this context
  if (SUCCEEDED(dev.As(&mt))) mt->SetMultithreadProtected(TRUE);
  make_rtv();
  // fullscreen triangle; ps = BGRA texture, psy = NV12/P010 planes (BT.709, limited range)
  const char* src = R"(
cbuffer C:register(b0){float4 k; float4 m; float4 a; float4 adj;}
Texture2D t0:register(t0); Texture2D t1:register(t1); Texture2D t2:register(t2); SamplerState s:register(s0);
float3 grade(float3 c){
  float l=dot(c,float3(0.2126,0.7152,0.0722)); c=lerp(float3(l,l,l),c,adj.z);
  c=(c-0.5)*adj.y+0.5+adj.x; return pow(saturate(c),1.0/max(adj.w,0.01));}
float4 fin(float4 c){c.rgb=grade(c.rgb);return c;}
float4 blur(Texture2D t,float2 u){float2 d=float2(a.z,a.z);return (t.Sample(s,u)*4+t.Sample(s,u+d)+t.Sample(s,u-d)+t.Sample(s,u+float2(d.x,-d.y))+t.Sample(s,u+float2(-d.x,d.y)))/8;}
float4 vs(uint i:SV_VertexID,out float2 uv:TEXCOORD):SV_Position{
  uv=float2((i<<1)&2,i&2); float2 p=uv*float2(2,-2)+float2(-1,1); uv=uv*k.xy+a.xy; return float4(p,0,1);}
float4 ps(float4 p:SV_Position,float2 uv:TEXCOORD):SV_Target{return fin(t0.Sample(s,uv));}
float4 psa(float4 p:SV_Position,float2 uv:TEXCOORD):SV_Target{return fin(blur(t0,uv))*a.w;}
float4 psy(float4 p:SV_Position,float2 uv:TEXCOORD):SV_Target{
  float y=(t0.Sample(s,uv).r-0.0627)*1.1644; float2 c=(t1.Sample(s,uv).rg-0.5)*1.1384;
  return fin(float4(y+1.5748*c.y,y-0.1873*c.x-0.4681*c.y,y+1.8556*c.x,1));}
float4 psya(float4 p:SV_Position,float2 uv:TEXCOORD):SV_Target{
  float y=(blur(t0,uv).r-0.0627)*1.1644; float2 c=(blur(t1,uv).rg-0.5)*1.1384;
  return fin(float4(y+1.5748*c.y,y-0.1873*c.x-0.4681*c.y,y+1.8556*c.x,1))*a.w;}
float3 yuv2rgb(float y,float u,float v){
  float lim=1-k.w; y=(y-0.0627*lim)*lerp(1.0,1.1644,lim); float2 c=(float2(u,v)-0.5)*lerp(1.0,1.1384,lim);
  return float3(y+m.x*c.y,y-m.y*c.x-m.z*c.y,y+m.w*c.x);}
float4 psp(float4 p:SV_Position,float2 uv:TEXCOORD):SV_Target{
  return fin(float4(yuv2rgb(t0.Sample(s,uv).r*k.z,t1.Sample(s,uv).r*k.z,t2.Sample(s,uv).r*k.z),1));}
float4 pspa(float4 p:SV_Position,float2 uv:TEXCOORD):SV_Target{
  return fin(float4(yuv2rgb(blur(t0,uv).r*k.z,blur(t1,uv).r*k.z,blur(t2,uv).r*k.z),1))*a.w;}
float4 psn(float4 p:SV_Position,float2 uv:TEXCOORD):SV_Target{
  float2 c=t1.Sample(s,uv).rg*k.z; return fin(float4(yuv2rgb(t0.Sample(s,uv).r*k.z,c.x,c.y),1));}
float4 psna(float4 p:SV_Position,float2 uv:TEXCOORD):SV_Target{
  float2 c=blur(t1,uv).rg*k.z; return fin(float4(yuv2rgb(blur(t0,uv).r*k.z,c.x,c.y),1))*a.w;})";
  ComPtr<ID3DBlob> vb, pb, pyb, ppb, pnb, pab, pyab, ppab, pnab;
  if (FAILED(D3DCompile(src, strlen(src), 0, 0, 0, "vs", "vs_4_0", 0, 0, &vb, 0)) ||
      FAILED(D3DCompile(src, strlen(src), 0, 0, 0, "ps", "ps_4_0", 0, 0, &pb, 0)) ||
      FAILED(D3DCompile(src, strlen(src), 0, 0, 0, "psy", "ps_4_0", 0, 0, &pyb, 0)) ||
      FAILED(D3DCompile(src, strlen(src), 0, 0, 0, "psp", "ps_4_0", 0, 0, &ppb, 0)) ||
      FAILED(D3DCompile(src, strlen(src), 0, 0, 0, "psn", "ps_4_0", 0, 0, &pnb, 0)) ||
      FAILED(D3DCompile(src, strlen(src), 0, 0, 0, "psa", "ps_4_0", 0, 0, &pab, 0)) ||
      FAILED(D3DCompile(src, strlen(src), 0, 0, 0, "psya", "ps_4_0", 0, 0, &pyab, 0)) ||
      FAILED(D3DCompile(src, strlen(src), 0, 0, 0, "pspa", "ps_4_0", 0, 0, &ppab, 0)) ||
      FAILED(D3DCompile(src, strlen(src), 0, 0, 0, "psna", "ps_4_0", 0, 0, &pnab, 0)))
    die("Shader compile failed");
  dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), 0, &vs);
  dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), 0, &ps);
  dev->CreatePixelShader(pyb->GetBufferPointer(), pyb->GetBufferSize(), 0, &psy);
  dev->CreatePixelShader(ppb->GetBufferPointer(), ppb->GetBufferSize(), 0, &psp);
  dev->CreatePixelShader(pnb->GetBufferPointer(), pnb->GetBufferSize(), 0, &psn);
  dev->CreatePixelShader(pab->GetBufferPointer(), pab->GetBufferSize(), 0, &psa);
  dev->CreatePixelShader(pyab->GetBufferPointer(), pyab->GetBufferSize(), 0, &psya);
  dev->CreatePixelShader(ppab->GetBufferPointer(), ppab->GetBufferSize(), 0, &pspa);
  dev->CreatePixelShader(pnab->GetBufferPointer(), pnab->GetBufferSize(), 0, &psna);
  D3D11_SAMPLER_DESC sd{};
  sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
  sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
  dev->CreateSamplerState(&sd, &smp);
  D3D11_BUFFER_DESC bd{64, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
  dev->CreateBuffer(&bd, 0, &cb);
}

// Hand OUR D3D11 device to FFmpeg so decoded surfaces live on the same device (no copies).
void init_hw() {
  hwdev = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
  if (!hwdev) return;
  ((AVD3D11VADeviceContext*)((AVHWDeviceContext*)hwdev->data)->hwctx)->device = dev.Get();
  dev->AddRef();  // FFmpeg releases it when hwdev is freed
  if (av_hwdevice_ctx_init(hwdev) < 0) av_buffer_unref(&hwdev);  // -> software decoding
}

static void make_tex(int w, int h) {
  D3D11_TEXTURE2D_DESC d{};
  d.Width = tw = w; d.Height = th = h; d.MipLevels = d.ArraySize = 1;
  d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
  d.Usage = D3D11_USAGE_DYNAMIC; d.BindFlags = D3D11_BIND_SHADER_RESOURCE; d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
  tex.Reset(); srv.Reset();
  dev->CreateTexture2D(&d, 0, &tex);
  dev->CreateShaderResourceView(tex.Get(), 0, &srv);
}

// Software YUV frames skip swscale: 1 = planar (3 planes), 2 = semi-planar (Y + interleaved UV), 0 = use swscale.
// Little-endian, 8..16 bit.
static int pkind(const AVFrame* f) {
  const AVPixFmtDescriptor* d = av_pix_fmt_desc_get((AVPixelFormat)f->format);
  if (!d || d->nb_components < 3 || !(d->flags & AV_PIX_FMT_FLAG_PLANAR) ||
      (d->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_BE | AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_BITSTREAM | AV_PIX_FMT_FLAG_HWACCEL)))
    return 0;
  int depth = d->comp[0].depth, b = depth > 8 ? 2 : 1;
  if (depth < 8 || depth > 16 || d->comp[0].plane != 0 || d->comp[0].step != b) return 0;
  if (d->comp[1].plane == 1 && d->comp[2].plane == 2 && d->comp[1].step == b && d->comp[2].step == b) return 1;
  if (d->comp[1].plane == 1 && d->comp[2].plane == 1 && d->comp[1].step == 2 * b && d->comp[2].step == 2 * b &&
      d->comp[1].offset == 0 && d->comp[2].offset == b)  // U before V (NV12-like, not NV21)
    return 2;
  return 0;
}

static void yuv_matrix(const AVFrame* f, float* m) {  // Cr->R, Cb->G, Cr->G, Cb->B
  static const float c[3][4] = {{1.5748f, 0.1873f, 0.4681f, 1.8556f},   // BT.709
                                {1.402f, 0.3441f, 0.7141f, 1.772f},     // BT.601
                                {1.4746f, 0.1646f, 0.5714f, 1.8814f}};  // BT.2020
  AVColorSpace cs = f->colorspace;
  bool b2020 = cs == AVCOL_SPC_BT2020_NCL || cs == AVCOL_SPC_BT2020_CL;
  bool b601 = cs == AVCOL_SPC_BT470BG || cs == AVCOL_SPC_SMPTE170M || (cs == AVCOL_SPC_UNSPECIFIED && f->height < 720);
  memcpy(m, c[b2020 ? 2 : b601 ? 1 : 0], sizeof c[0]);
}

static void make_planes(const AVFrame* f, const AVPixFmtDescriptor* d, int kind) {
  int bytes = d->comp[0].depth > 8 ? 2 : 1;
  for (int i = 0; i < 3; i++) {
    ptex[i].Reset(); psrv[i].Reset();
    if (i == 2 && kind == 2) break;
    int w = i ? (f->width + (1 << d->log2_chroma_w) - 1) >> d->log2_chroma_w : f->width;
    int h = i ? (f->height + (1 << d->log2_chroma_h) - 1) >> d->log2_chroma_h : f->height;
    D3D11_TEXTURE2D_DESC t{};
    t.Width = pdw[i] = w; t.Height = pdh[i] = h; t.MipLevels = t.ArraySize = 1;
    t.Format = kind == 2 && i == 1 ? (bytes == 2 ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM)
                                   : (bytes == 2 ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM);
    t.SampleDesc.Count = 1; t.Usage = D3D11_USAGE_DYNAMIC; t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    t.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    dev->CreateTexture2D(&t, 0, &ptex[i]);
    dev->CreateShaderResourceView(ptex[i].Get(), 0, &psrv[i]);
  }
  pbytes = bytes; pkw = f->width; pkh = f->height; pkf = f->format;
}

// Copy the planes into the GPU textures. Write-combined memory is slow to fill, so big frames are copied by
// four threads at once (luma in two halves + the two chroma planes).
static void upload_planes(const AVFrame* f, int kind) {
  int np = kind == 2 ? 2 : 3, mapped = 0;
  D3D11_MAPPED_SUBRESOURCE m[3]{};
  for (; mapped < np; mapped++)
    if (FAILED(cx->Map(ptex[mapped].Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m[mapped]))) break;
  if (mapped == np) {
    struct Job { uint8_t* dst; size_t dp; const uint8_t* src; ptrdiff_t sp; int rows; size_t rb; };
    auto rb = [&](int i) { return (size_t)pdw[i] * pbytes * (kind == 2 && i == 1 ? 2 : 1); };
    std::vector<Job> jobs;
    int h0 = pdh[0] / 2;
    auto* d0 = (uint8_t*)m[0].pData;
    jobs.push_back({d0, m[0].RowPitch, f->data[0], f->linesize[0], h0, rb(0)});
    jobs.push_back({d0 + (size_t)h0 * m[0].RowPitch, m[0].RowPitch, f->data[0] + (ptrdiff_t)h0 * f->linesize[0],
                    f->linesize[0], pdh[0] - h0, rb(0)});
    for (int i = 1; i < np; i++)
      jobs.push_back({(uint8_t*)m[i].pData, m[i].RowPitch, f->data[i], f->linesize[i], pdh[i], rb(i)});
    auto run = [](const Job& j) { for (int r = 0; r < j.rows; r++) memcpy(j.dst + r * j.dp, j.src + r * j.sp, j.rb); };
    if ((size_t)f->width * f->height >= (4u << 20)) {
      std::vector<std::thread> ts;
      for (size_t i = 1; i < jobs.size(); i++) ts.emplace_back(run, std::cref(jobs[i]));
      run(jobs[0]);
      for (auto& t : ts) t.join();
    } else for (auto& j : jobs) run(j);
  }
  for (int i = 0; i < mapped; i++) cx->Unmap(ptex[i].Get(), 0);
}

void draw() {
  if (lastf && lastf->format == AV_PIX_FMT_VULKAN) { vk_draw(); return; }
  RECT r; GetClientRect(hvideo, &r);
  float W = (float)r.right, H = (float)r.bottom;
  if (!rtv || W < 1 || H < 1) return;
  float black[4] = {0, 0, 0, 1};
  cx->OMSetRenderTargets(1, rtv.GetAddressOf(), 0);
  cx->ClearRenderTargetView(rtv.Get(), black);
  ComPtr<ID3D11ShaderResourceView> y, c;
  ID3D11ShaderResourceView* v[3] = {srv.Get(), nullptr, nullptr};
  ID3D11PixelShader* pshader = ps.Get();
  ID3D11PixelShader* ambientShader = psa.Get();
  float k[16] = {1, 1, 1, 0, 1.5748f, 0.1873f, 0.4681f, 1.8556f, 0, 0, 0, 0, 0, 1, 1, 1};
  float padX = 1, padY = 1;
  if (lastf && lastf->format == AV_PIX_FMT_D3D11) {  // zero-copy: sample the decoder surface directly
    auto* t = (ID3D11Texture2D*)lastf->data[0];
    D3D11_TEXTURE2D_DESC td;
    t->GetDesc(&td);
    bool p10 = td.Format == DXGI_FORMAT_P010;  // else NV12
    D3D11_SHADER_RESOURCE_VIEW_DESC d{};
    d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    d.Texture2DArray.MipLevels = 1;
    d.Texture2DArray.FirstArraySlice = (UINT)(intptr_t)lastf->data[1];
    d.Texture2DArray.ArraySize = 1;
    d.Format = p10 ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM;  // luma plane
    dev->CreateShaderResourceView(t, &d, &y);
    d.Format = p10 ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;  // interleaved chroma plane
    dev->CreateShaderResourceView(t, &d, &c);
    padX = (float)lastf->width / td.Width; padY = (float)lastf->height / td.Height;  // crop codec padding
    pshader = psy.Get(); ambientShader = psya.Get(); v[0] = y.Get(); v[1] = c.Get();
  } else if (lastf && lastf->format != AV_PIX_FMT_D3D11 && pkind(lastf)) {  // software YUV: planes were uploaded by show()
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get((AVPixelFormat)lastf->format);
    int depth = d->comp[0].depth;
    for (int i = 0; i < 3; i++) v[i] = psrv[i].Get();
    pshader = pkind(lastf) == 1 ? psp.Get() : psn.Get();
    ambientShader = pkind(lastf) == 1 ? pspa.Get() : psna.Get();
    k[2] = depth > 8 ? 65535.f / (float)(((1 << depth) - 1) << d->comp[0].shift) : 1.f;  // 16-bit texel -> 0..1 code range
    k[3] = lastf->color_range == AVCOL_RANGE_JPEG ? 1.f : 0.f;
    yuv_matrix(lastf, k + 4);
  }
  if (v[0] && (pshader == ps.Get() || v[1]) && (pshader != psp.Get() || v[2])) {
    ViewGeometry g;
    if (mediaKind == MK_IMAGE) {  // still image: ignore aspect/crop/zoom modes, the wheel owns the scale
      g.displayDar = std::max(0.05, dar);
      g.targetScale = imageZoom;
    } else {
      g = view_geometry(dar, W / std::max(1.f, H));
    }
    k[0] *= (float)g.cropW; k[1] *= (float)g.cropH;
    k[8] = padX * (float)(1 - g.cropW) * 0.5f;
    k[9] = padY * (float)(1 - g.cropH) * 0.5f;
    k[12] = brightness; k[13] = contrast; k[14] = saturation; k[15] = gamma;
    float dw = (float)g.displayDar;  // display width in "height" units: honours pixel aspect
    float s = std::min(W / dw, H), w = dw * s, h = s;  // letterbox / fit
    w *= (float)g.targetScale; h *= (float)g.targetScale;
    float offX = 0, offY = 0;
    if (mediaKind == MK_IMAGE) {  // pan only along axes with hidden overflow
      if (w > W) offX = imagePanX * (w - W) * 0.5f;
      if (h > H) offY = imagePanY * (h - H) * 0.5f;
    }
    cx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cx->VSSetShader(vs.Get(), 0, 0); cx->PSSetShaderResources(0, 3, v); cx->PSSetSamplers(0, 1, smp.GetAddressOf());
    cx->VSSetConstantBuffers(0, 1, cb.GetAddressOf()); cx->PSSetConstantBuffers(0, 1, cb.GetAddressOf());
    if (ambientLight && (w < W - 1 || h < H - 1)) {
      // A rack of progressively enlarged copies: largest first, then smaller layers, so every letterbox
      // field receives video-derived colour rather than a single stretched backdrop.
      float need = std::max(W / w, H / h) * ambientExpand / 100.f;
      auto copies = [&](float tw, float th, float sx, float sy) {
        for (int i = ambientCopies; i >= 1; --i) {
          float scale = 1.f + (need - 1.f) * i / ambientCopies;
          float lw = w * scale * sx, lh = h * scale * sy;
          D3D11_VIEWPORT layer{(tw - lw) * .5f, (th - lh) * .5f, lw, lh, 0, 1};
          float bg[16]; memcpy(bg, k, sizeof bg);
          bg[10] = ambientBlur * .001f;
          bg[11] = (100 - ambientDarken) / 100.f;
          cx->RSSetViewports(1, &layer); cx->UpdateSubresource(cb.Get(), 0, 0, bg, 0, 0);
          cx->PSSetShader(ambientShader, 0, 0); cx->Draw(3, 0);
        }
      };
      if (ambientResolution >= 100) {
        copies(W, H, 1, 1);
      } else {  // low-resolution copies: render small, then upscale (the blur hides the difference)
        int aw = std::max(1, (int)(W * ambientResolution / 100)), ah = std::max(1, (int)(H * ambientResolution / 100));
        if (aw != ambW || ah != ambH || !ambRtv) {
          ambW = aw; ambH = ah;
          ambTex.Reset(); ambSrv.Reset(); ambRtv.Reset();
          D3D11_TEXTURE2D_DESC d{};
          d.Width = aw; d.Height = ah; d.MipLevels = d.ArraySize = 1;
          d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
          d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
          if (SUCCEEDED(dev->CreateTexture2D(&d, 0, &ambTex))) {
            dev->CreateShaderResourceView(ambTex.Get(), 0, &ambSrv);
            dev->CreateRenderTargetView(ambTex.Get(), 0, &ambRtv);
          } else { ambW = ambH = 0; }
        }
        if (ambRtv) {
          cx->OMSetRenderTargets(1, ambRtv.GetAddressOf(), nullptr);
          cx->ClearRenderTargetView(ambRtv.Get(), black);
          copies((float)aw, (float)ah, (float)aw / W, (float)ah / H);
          cx->OMSetRenderTargets(1, rtv.GetAddressOf(), 0);
          float blit[16] = {1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1};
          D3D11_VIEWPORT full{0, 0, W, H, 0, 1};
          cx->RSSetViewports(1, &full);
          cx->UpdateSubresource(cb.Get(), 0, 0, blit, 0, 0);
          ID3D11ShaderResourceView* av[3] = {ambSrv.Get(), nullptr, nullptr};
          cx->PSSetShaderResources(0, 3, av);
          cx->PSSetShader(ps.Get(), 0, 0); cx->Draw(3, 0);
          cx->PSSetShaderResources(0, 3, v);
        }
      }
    }
    D3D11_VIEWPORT vp{(W - w) / 2 + offX, (H - h) / 2 + offY, w, h, 0, 1};
    cx->RSSetViewports(1, &vp);
    cx->UpdateSubresource(cb.Get(), 0, 0, k, 0, 0);
    cx->PSSetShader(pshader, 0, 0);
    cx->Draw(3, 0);
    ID3D11ShaderResourceView* none[3] = {};
    cx->PSSetShaderResources(0, 3, none);  // let the decoder reuse the surface
  }
  sc->Present(1, 0);
}

void image_zoom_step(int n) {
  float z = std::clamp(imageZoom * std::pow(1.15f, (float)n), 1.0f, 8.0f);
  if (z != imageZoom) {
    imageZoom = z;
    if (imageZoom <= 1.001f) { imageZoom = 1; imagePanX = imagePanY = 0; }
    draw();
  }
  wchar_t b[32];
  swprintf(b, 32, L"Zoom %.0f%%", imageZoom * 100.0f);
  osdShow(b);
}

void image_pan_px(int dx, int dy) {
  RECT r;
  GetClientRect(hvideo, &r);
  float W = (float)r.right, H = (float)r.bottom;
  if (W < 1 || H < 1) return;
  float dw = (float)std::max(0.05, dar), s = std::min(W / dw, H);
  float w = dw * s * imageZoom, h = s * imageZoom;
  if (w > W) imagePanX = std::clamp(imagePanX + 2.f * dx / (w - W), -1.f, 1.f);
  else imagePanX = 0;
  if (h > H) imagePanY = std::clamp(imagePanY + 2.f * dy / (h - H), -1.f, 1.f);
  else imagePanY = 0;
  draw();
}

void hd709(SwsContext* s, const AVFrame* f) {  // swscale assumes BT.601 unless told otherwise
  if (f->height < 720) return;
  const int* c = sws_getCoefficients(SWS_CS_ITU709);
  sws_setColorspaceDetails(s, c, f->color_range == AVCOL_RANGE_JPEG, c, 1, 0, 1 << 16, 1 << 16);
}

// Scale one frame into an image file. Shared by frame snapshots and the photo editor.
bool encode_image_file(const AVFrame* src, int dstW, int dstH, AVPixelFormat pix, AVCodecID codecId,
                              const std::wstring& path) {
  AVFrame* out = av_frame_alloc();
  out->format = pix; out->width = dstW; out->height = dstH;
  SwsContext* s = sws_getContext(src->width, src->height, (AVPixelFormat)src->format, dstW, dstH, pix,
                                 SWS_BICUBIC, nullptr, nullptr, nullptr);
  const AVCodec* enc = avcodec_find_encoder(codecId);
  AVCodecContext* e = enc ? avcodec_alloc_context3(enc) : nullptr;
  AVPacket* pk = av_packet_alloc();
  bool ok = s && e && pk && av_frame_get_buffer(out, 0) >= 0;
  if (ok) {
    hd709(s, src);
    sws_scale(s, src->data, src->linesize, 0, src->height, out->data, out->linesize);
    e->width = dstW; e->height = dstH; e->pix_fmt = pix; e->time_base = {1, 1};
    if (codecId == AV_CODEC_ID_MJPEG) { e->color_range = AVCOL_RANGE_JPEG; e->qmin = 2; e->qmax = 5; }
    ok = avcodec_open2(e, enc, nullptr) >= 0 && avcodec_send_frame(e, out) >= 0 && avcodec_receive_packet(e, pk) >= 0;
  }
  if (ok) {
    FILE* fp = _wfopen(path.c_str(), L"wb");
    ok = fp && fwrite(pk->data, 1, pk->size, fp) == (size_t)pk->size;
    if (fp) fclose(fp);
  }
  av_packet_free(&pk);
  avcodec_free_context(&e);
  sws_freeContext(s);
  av_frame_free(&out);
  return ok;
}

// Put f (time t) on screen. The previous frame goes to the history (dir > 0) or to the "future" list when
// stepping back (dir < 0), so frame steps within the last kHist frames need no decoding at all.
void show(AVFrame* f, double t, int dir) {  // takes ownership of f
  if (lastf) {
    if (dir > 0) hist.push_back({lastf, lastfT}); else fut.push_front({lastf, lastfT});
    lastf = nullptr;
  }
  while (hist.size() + fut.size() > (size_t)hmax) {
    if (!hist.empty()) { av_frame_free(&hist.front().f); hist.pop_front(); }
    else { av_frame_free(&fut.back().f); fut.pop_back(); }
  }
  lastf = f; lastfT = curT = t;
  AVRational sar = (fmt && vi >= 0) ? av_guess_sample_aspect_ratio(fmt, fmt->streams[vi], f) : AVRational{1, 1};
  dar = (double)f->width / f->height * (sar.num > 0 && sar.den > 0 ? av_q2d(sar) : 1.0);
  select_surface(f->format == AV_PIX_FMT_VULKAN);
  if (f->format == AV_PIX_FMT_VULKAN) { tw = f->width; th = f->height; vk_draw(); return; }
  if (f->format == AV_PIX_FMT_D3D11) { tw = f->width; th = f->height; draw(); return; }
  if (int kind = pkind(f)) {  // software YUV frame (ProRes, software H.264...): colour conversion happens on the GPU
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get((AVPixelFormat)f->format);
    if (f->width != pkw || f->height != pkh || f->format != pkf) make_planes(f, d, kind);
    tw = f->width; th = f->height;
    upload_planes(f, kind);
    draw();
    return;
  }
  if (f->width != tw || f->height != th) make_tex(f->width, f->height);
  sws = sws_getCachedContext(sws, f->width, f->height, (AVPixelFormat)f->format, f->width, f->height,
                             AV_PIX_FMT_BGRA, SWS_FAST_BILINEAR, 0, 0, 0);
  hd709(sws, f);
  D3D11_MAPPED_SUBRESOURCE m;
  if (FAILED(cx->Map(tex.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
  uint8_t* d[1] = {(uint8_t*)m.pData};
  int ls[1] = {(int)m.RowPitch};
  sws_scale(sws, f->data, f->linesize, 0, f->height, d, ls);
  cx->Unmap(tex.Get(), 0);
  draw();
}

// A still has no timeline, so a quarter turn is one re-upload: turn the pixels, then let show() own the
// texture and recompute the display aspect. Software frames only; a GPU-only frame has no CPU pixels here.
void image_rotate(int dir) {
  if (!lastf || mediaKind != MK_IMAGE) return;
  if (lastf->format == AV_PIX_FMT_D3D11 || lastf->format == AV_PIX_FMT_VULKAN) return;
  int w = lastf->width, h = lastf->height;
  if (w < 1 || h < 1) return;
  AVFrame* src = av_frame_alloc();
  AVFrame* out = av_frame_alloc();
  bool ok = src && out;
  if (ok) {
    src->format = AV_PIX_FMT_BGRA; src->width = w; src->height = h;
    out->format = AV_PIX_FMT_BGRA; out->width = h; out->height = w;
    ok = av_frame_get_buffer(src, 0) >= 0 && av_frame_get_buffer(out, 0) >= 0;
  }
  SwsContext* s = ok ? sws_getContext(w, h, (AVPixelFormat)lastf->format, w, h, AV_PIX_FMT_BGRA, SWS_BILINEAR,
                                      nullptr, nullptr, nullptr) : nullptr;
  bool done = false;
  if (s) {
    hd709(s, lastf);
    sws_scale(s, lastf->data, lastf->linesize, 0, h, src->data, src->linesize);
    for (int y = 0; y < h; ++y) {
      const uint8_t* row = src->data[0] + (size_t)y * src->linesize[0];
      for (int x = 0; x < w; ++x) {
        int dx = dir > 0 ? h - 1 - y : y, dy = dir > 0 ? x : w - 1 - x;
        memcpy(out->data[0] + (size_t)dy * out->linesize[0] + (size_t)dx * 4, row + (size_t)x * 4, 4);
      }
    }
    imageZoom = 1; imagePanX = imagePanY = 0;
    av_frame_free(&lastf);
    show(out, curT);
    out = nullptr;
    done = true;
  }
  sws_freeContext(s);
  av_frame_free(&src);
  av_frame_free(&out);
  if (!done) show_info(L"VYKRON", L"This image could not be rotated.");
}
