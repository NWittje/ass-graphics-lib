// Generated from public ABI headers by tools/generate-bindings.ps1. Do not edit.
using System.Runtime.InteropServices;
namespace Ass.Graphics;
public static unsafe class LayoutNative {
 [DllImport("ass_graphics_lib", ExactSpelling=true, CallingConvention=CallingConvention.Cdecl)]
 public static extern int ag_bounds_set_many(NativePlacement* placements, uint count);
}
