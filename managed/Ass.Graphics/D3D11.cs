using System.Runtime.InteropServices;
namespace Ass.Graphics;
[StructLayout(LayoutKind.Sequential)]
public struct D3D11AdapterId { public uint Low; public int High; }
[StructLayout(LayoutKind.Sequential)]
public struct PixelRect { public int Left,Top,Right,Bottom; }
[StructLayout(LayoutKind.Sequential)]
public unsafe struct D3D11Monitor {
 public uint Size,Version;public nint Monitor;public D3D11AdapterId Adapter;public PixelRect Desktop,Work;
 public uint Primary,Reserved;public fixed char Device[32];
}
public enum D3D11Driver:uint {Adapter=0,Warp=1}
public enum D3D11SwapMode:uint {Rgba8Discard=0,Bgra8Flip=1}
[StructLayout(LayoutKind.Sequential)]
public struct D3D11DeviceDesc {
 public uint Size,Version;public D3D11AdapterId Adapter;public D3D11Driver Driver;public uint Reserved;
 public static D3D11DeviceDesc ForAdapter(D3D11AdapterId adapter)=>new(){Size=24,Version=1,Adapter=adapter};
 public static D3D11DeviceDesc Warp()=>new(){Size=24,Version=1,Driver=D3D11Driver.Warp};
}
/// <summary>Borrowed COM pointers; resource creation outside a frame is allowed. Context commands require a frame.</summary>
[StructLayout(LayoutKind.Sequential)]
public struct D3D11NativeDevice {
 public uint Size,Version;public nint Device,Immediate;public ulong DeviceId,Generation,Creations;
 public D3D11AdapterId Adapter;public uint FeatureLevel;public D3D11Driver Driver;public uint SurfaceCount,Reserved;
}
[StructLayout(LayoutKind.Sequential)]
public struct D3D11SurfaceDesc {public uint Size,Version;public D3D11SwapMode SwapMode;public uint GuardPixels;}
/// <summary>Borrowed pointers expire at frame end. Scene targets include guard; output stays client-sized.</summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct D3D11NativeFrame {
 public uint Size,Version;public ulong DeviceId,Generation,FrameId;public nint Device,Immediate,SceneTarget,SceneDepth,SceneSource,OutputTarget;
 public uint Width,Height,SceneWidth,SceneHeight,GuardPixels;public D3D11SwapMode SwapMode;
 public fixed float TexelSize[2];public fixed float SourceRect[4];
}
[StructLayout(LayoutKind.Sequential)]
public struct D3D11SurfaceInfo {
 public uint Size,Version;public nint Window,Monitor,SwapChain;public ulong DeviceId,Generation,TargetGeneration,FrameId,Draws,Presents;
 public D3D11AdapterId Adapter;public uint ClientWidth,ClientHeight,BufferWidth,BufferHeight,SceneWidth,SceneHeight,GuardPixels;
 public D3D11SwapMode SwapMode;public uint Format,SwapEffect,BufferCount,FrameActive,FrameReady,LastSyncInterval;
 public int LastResult;public uint Reserved;
}
internal static unsafe class D3D11Native {
 [UnmanagedFunctionPointer(CallingConvention.Cdecl)]internal delegate void MonitorCallback(nint user,D3D11Monitor* monitor);
 const string Library="ass_graphics_lib";
 [DllImport(Library,ExactSpelling=true,CallingConvention=CallingConvention.Cdecl)]internal static extern int ag_d3d11_monitors(GraphicsHandle context,MonitorCallback callback,nint user);
 [DllImport(Library,ExactSpelling=true,CallingConvention=CallingConvention.Cdecl)]internal static extern int ag_d3d11_device_create(GraphicsHandle context,D3D11DeviceDesc* desc,nint* result);
 [DllImport(Library,ExactSpelling=true,CallingConvention=CallingConvention.Cdecl)]internal static extern int ag_d3d11_device_for_monitor(GraphicsHandle context,nint monitor,nint* result);
 [DllImport(Library,ExactSpelling=true,CallingConvention=CallingConvention.Cdecl)]internal static extern int ag_d3d11_device_native(GraphicsHandle device,D3D11NativeDevice* result);
 [DllImport(Library,ExactSpelling=true,CallingConvention=CallingConvention.Cdecl)]internal static extern int ag_d3d11_device_reset(GraphicsHandle device);
 [DllImport(Library,ExactSpelling=true,CallingConvention=CallingConvention.Cdecl)]internal static extern int ag_d3d11_surface_create(GraphicsHandle device,nint window,D3D11SurfaceDesc* desc,nint* result);
 [DllImport(Library,ExactSpelling=true,CallingConvention=CallingConvention.Cdecl)]internal static extern int ag_d3d11_surface_begin(GraphicsHandle surface,D3D11NativeFrame* result);
 // The frame holds its own DangerousAddRef for the whole reservation, so end
 // remains valid even when Dispose has marked the public SafeHandle closed.
 [DllImport(Library,ExactSpelling=true,CallingConvention=CallingConvention.Cdecl)]internal static extern int ag_d3d11_surface_end(nint surface,ulong frameId,uint completed);
 [DllImport(Library,ExactSpelling=true,CallingConvention=CallingConvention.Cdecl)]internal static extern int ag_d3d11_surface_present(GraphicsHandle surface,uint interval);
 [DllImport(Library,ExactSpelling=true,CallingConvention=CallingConvention.Cdecl)]internal static extern int ag_d3d11_surface_info_get(GraphicsHandle surface,D3D11SurfaceInfo* result);
 [DllImport(Library,ExactSpelling=true,CallingConvention=CallingConvention.Cdecl)]internal static extern int ag_d3d11_surface_reset(GraphicsHandle surface);
 [DllImport(Library,ExactSpelling=true,CallingConvention=CallingConvention.Cdecl)]internal static extern int ag_d3d11_surface_export_png(GraphicsHandle surface,char* file);
}
public sealed unsafe class D3D11Device:GraphicsObject {
 public D3D11Device(GraphicsContext context,nint monitor){nint h;GraphicsError.Check(D3D11Native.ag_d3d11_device_for_monitor(context.Raw,monitor,&h));Handle=new(h,context.Handle);}
 public D3D11Device(GraphicsContext context,D3D11DeviceDesc desc){nint h;GraphicsError.Check(D3D11Native.ag_d3d11_device_create(context.Raw,&desc,&h));Handle=new(h,context.Handle);}
 public D3D11NativeDevice Native {get {D3D11NativeDevice d=new(){Size=72,Version=1};GraphicsError.Check(D3D11Native.ag_d3d11_device_native(H,&d));return d;}}
 public void Reset()=>GraphicsError.Check(D3D11Native.ag_d3d11_device_reset(H));
 public static D3D11Monitor[] Monitors(GraphicsContext context){List<D3D11Monitor> result=[];Exception? failure=null;D3D11Native.MonitorCallback callback=(_,m)=>{try {result.Add(*m);}catch(Exception e){failure=e;}};GraphicsError.Check(D3D11Native.ag_d3d11_monitors(context.Raw,callback,0));GC.KeepAlive(callback);if(failure is not null)throw failure;return result.ToArray();}
}
/// <summary>Application-owned HWND attachment. All operations/disposal use its creating UI thread.</summary>
public sealed unsafe class D3D11Surface:GraphicsObject {
 readonly int thread=Environment.CurrentManagedThreadId;
 GraphicsHandle? frameOwner;ulong frameToken;bool frameActive;
 public D3D11Surface(D3D11Device device,nint window,uint guardPixels=16,D3D11SwapMode mode=D3D11SwapMode.Rgba8Discard){nint h;D3D11SurfaceDesc d=new(){Size=16,Version=1,SwapMode=mode,GuardPixels=guardPixels};GraphicsError.Check(D3D11Native.ag_d3d11_surface_create(device.Raw,window,&d,&h));Handle=new(h,device.Handle);}
 void Ui(){if(Environment.CurrentManagedThreadId!=thread)throw new InvalidOperationException("D3D11 frame requires creating UI thread");}
 public Frame Begin(){
  Ui();if(frameActive)throw new InvalidOperationException("A frame is already active");
  var owner=H;bool held=false;owner.DangerousAddRef(ref held);
  try{D3D11NativeFrame data=new(){Size=128,Version=1};var hr=D3D11Native.ag_d3d11_surface_begin(owner,&data);GraphicsError.Check(hr);
   if(hr!=0){owner.DangerousRelease();return default;}
   frameOwner=owner;frameToken=data.FrameId;frameActive=true;return new(this,data);
  }catch{if(held)owner.DangerousRelease();throw;}
 }
 bool End(ulong token,bool completed){
  Ui();if(!frameActive||token!=frameToken)return false;var owner=frameOwner!;
  var hr=D3D11Native.ag_d3d11_surface_end(owner.DangerousGetHandle(),token,completed?1u:0u);
  GraphicsError.Check(hr);frameActive=false;frameOwner=null;owner.DangerousRelease();return hr==0;
 }
 // A stack-only value avoids per-frame managed allocation. Copies share the
 // surface's token/latch, so duplicate Dispose cannot release a SafeHandle twice.
 public readonly ref struct Frame {
  readonly D3D11Surface? owner;public readonly D3D11NativeFrame Native;
  internal Frame(D3D11Surface surface,D3D11NativeFrame data){owner=surface;Native=data;}
  public bool Active=>owner is not null&&owner.frameActive&&owner.frameToken==Native.FrameId;
  public bool Commit()=>owner?.End(Native.FrameId,true)??false;
  public void Dispose(){owner?.End(Native.FrameId,false);}
 }
 public int Present(uint syncInterval){Ui();var hr=D3D11Native.ag_d3d11_surface_present(H,syncInterval);GraphicsError.Check(hr);return hr;}
 public D3D11SurfaceInfo Info {get {D3D11SurfaceInfo d=new(){Size=152,Version=1};GraphicsError.Check(D3D11Native.ag_d3d11_surface_info_get(H,&d));return d;}}
 public void ResetTargets(){Ui();GraphicsError.Check(D3D11Native.ag_d3d11_surface_reset(H));}
 public void ExportPng(string file){Ui();fixed(char* p=file)GraphicsError.Check(D3D11Native.ag_d3d11_surface_export_png(H,p));}
}
