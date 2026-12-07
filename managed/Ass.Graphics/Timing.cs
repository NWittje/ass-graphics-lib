using System.Runtime.InteropServices;
namespace Ass.Graphics;
public enum TimingMode:uint { Legacy=0, Off=1, Sampled=2 }
[StructLayout(LayoutKind.Sequential)]
public struct DisplayTimingPolicy
{
    public uint Size,Version;
    public TimingMode Mode;
    public uint SampleInterval;
    public DisplayTimingPolicy(TimingMode mode,uint interval)
    { Size=16;Version=1;Mode=mode;SampleInterval=interval; }
}
[Flags]
public enum TimingFlags:uint
{
    OrderedSubmitted=1,SourceUpdated=2,Composited=4,PresentCalled=8,Failed=16
}
[StructLayout(LayoutKind.Sequential)]
public struct DisplayTiming
{
    public uint Size,Version;
    public ulong SampleId,DeviceGeneration,OrderedSequence,CompositedSequence,AdmissionSequence,DroppedSamples;
    public uint GpuKnown,GpuDisjoint,GpuPending;
    public TimingFlags Flags;
    public double GpuTotalMs,GpuSourceMs,GpuGraphMs,CpuRenderMs,CpuPresentMs,CpuAdmissionMs;
}
internal static unsafe class TimingNative
{
    [DllImport("ass_graphics_lib",ExactSpelling=true,CallingConvention=CallingConvention.Cdecl)]
    internal static extern int ag_display_timing_get(GraphicsHandle display,DisplayTiming* result);
    [DllImport("ass_graphics_lib",ExactSpelling=true,CallingConvention=CallingConvention.Cdecl)]
    internal static extern int ag_display_timing_policy_get(GraphicsHandle display,DisplayTimingPolicy* result);
    [DllImport("ass_graphics_lib",ExactSpelling=true,CallingConvention=CallingConvention.Cdecl)]
    internal static extern int ag_display_timing_policy_set(GraphicsHandle display,DisplayTimingPolicy* value);
    internal static DisplayTimingPolicy Policy(GraphicsHandle display)
    {
        DisplayTimingPolicy result=new(TimingMode.Legacy,1);
        GraphicsError.Check(ag_display_timing_policy_get(display,&result));return result;
    }
    internal static void Policy(GraphicsHandle display,DisplayTimingPolicy value)
    { GraphicsError.Check(ag_display_timing_policy_set(display,&value)); }
    internal static DisplayTiming Read(GraphicsHandle display)
    {
        DisplayTiming result=new(){Size=(uint)sizeof(DisplayTiming),Version=1};
        GraphicsError.Check(ag_display_timing_get(display,&result));return result;
    }
}
/// <summary>Sample-correlated GPU/render CPU timing; admission fields are independent latest CPU preparation.</summary>
public static class DisplayTimingExtensions
{
    public static DisplayTimingPolicy TimingPolicy(this Display display)=>TimingNative.Policy(display.Raw);
    public static DisplayTimingPolicy TimingPolicy(this OrderedDisplay display)=>TimingNative.Policy(display.Raw);
    public static void TimingPolicy(this Display display,DisplayTimingPolicy value)=>TimingNative.Policy(display.Raw,value);
    public static void TimingPolicy(this OrderedDisplay display,DisplayTimingPolicy value)=>TimingNative.Policy(display.Raw,value);
    public static DisplayTiming Timing(this Display display)=>TimingNative.Read(display.Raw);
    public static DisplayTiming Timing(this OrderedDisplay display)=>TimingNative.Read(display.Raw);
}
