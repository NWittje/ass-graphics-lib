using System.Buffers;
using System.Runtime.InteropServices;
namespace Ass.Graphics;

[StructLayout(LayoutKind.Sequential)]
public struct NativePlacement
{
    public nint Object;
    public Rect Bounds;
}

public readonly record struct Placement(GraphicsObject Object, Rect Bounds);

/// <summary>UI-thread sibling geometry/presentation barrier. Listed dirty native UI clients paint synchronously; graphics snapshots stay queued.</summary>
public static unsafe class Layout
{
    public static void Place(ReadOnlySpan<Placement> placements)
    {
        if (placements.IsEmpty)
            return;
        var wire = ArrayPool<NativePlacement>.Shared.Rent(placements.Length);
        GraphicsHandle[]? held = null;
        int retained = 0;
        try
        {
            held = ArrayPool<GraphicsHandle>.Shared.Rent(placements.Length);
            for (int i = 0; i < placements.Length; ++i)
            {
                var target = placements[i].Object ?? throw new ArgumentNullException(nameof(placements));
                var handle = target.Raw;
                bool added = false;
                handle.DangerousAddRef(ref added);
                held[retained++] = handle;
                wire[i] = new NativePlacement { Object = handle.DangerousGetHandle(), Bounds = placements[i].Bounds };
            }
            fixed (NativePlacement* data = wire)
                GraphicsError.Check(LayoutNative.ag_bounds_set_many(data, (uint)placements.Length));
        }
        finally
        {
            for (int i = retained - 1; i >= 0; --i)
                held![i].DangerousRelease();
            if (held is not null)
                ArrayPool<GraphicsHandle>.Shared.Return(held, clearArray: true);
            ArrayPool<NativePlacement>.Shared.Return(wire);
        }
    }
}
