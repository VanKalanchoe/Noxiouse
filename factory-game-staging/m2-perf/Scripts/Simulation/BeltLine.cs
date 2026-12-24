using System;

namespace FactoryGame.Simulation;

// One belt run as the simulation sees it: a straight 1D line from 0 (start) to Length (end), whatever its shape in the world.
//
// Model C3 (gap encoding, plan section 4.2). Instead of one position per item it keeps the gap in front of each item:
//   gap[0] = Length - position of the front item, gap[i] = position of item i-1 - position of item i.
// Items behind a moving item move with it, so their gaps stay the same and cost nothing: per tick only the front-most item
// that can still move is touched, plus the few items behind it that are closing up to it. A belt that is backed up
// (every gap at its minimum) costs nothing at all. The results are exactly those of the M1 model (C2): FactoryBench checks
// both against each other every tick.
public sealed class BeltLine
{
    public readonly int Id;
    public readonly int Length;   // subs
    public readonly int Speed;    // subs per tick
    public readonly int Spacing;  // subs between two items (minimum)

    // Ring buffers, logical index 0 = the front item (closest to the end).
    private int[] _gap = new int[16];
    private ItemType[] _item = new ItemType[16];
    private int _head;            // where logical index 0 is in the arrays
    private int _count;

    private int _tailPos;         // position of the last item (the one closest to the start)
    private int _firstMovable;    // front-most item that can still move this tick; == _count: none can
    private int _movedFrom;       // items [_movedFrom, _movedEnd) moved in the last tick (for smooth drawing)
    private int _movedEnd;

    // Positions are only needed for drawing and hashing: worked out once after a change, when first asked for.
    private int[] _posCache = Array.Empty<int>();
    private bool _posCacheValid;
    private int _version;

    public BeltLine(int id, int length, int speed, int spacing)
    {
        Id = id;
        Length = length;
        Speed = speed;
        Spacing = spacing;
    }

    public int Count => _count;

    // Changes whenever an item is added, taken or moved: a drawer that saw the same Version and !AnyMoved last frame draws the
    // same picture again and can skip the line.
    public int Version => _version;
    public bool AnyMoved => _movedEnd > _movedFrom;   // did any item move in the last tick (drawn slid back by the tick's alpha)

    public int PositionAt(int index)
    {
        if (!_posCacheValid)
            RebuildPositions();
        return _posCache[index];
    }

    public ItemType ItemAt(int index) => _item[Slot(index)];
    public bool MovedAt(int index) => index >= _movedFrom && index < _movedEnd;   // did it move in the last tick

    // The start is free when the last item has moved at least one spacing away from it.
    public bool CanInsert => _count == 0 || _tailPos >= Spacing;

    public bool TryInsert(ItemType item)
    {
        if (!CanInsert)
            return false;
        if (_count == _gap.Length)
            Grow();

        int gap = _count == 0 ? Length : _tailPos;
        int minGap = _count == 0 ? 0 : Spacing;
        int slot = Slot(_count);
        _gap[slot] = gap;
        _item[slot] = item;
        if (_firstMovable == _count && gap <= minGap)
            _firstMovable = _count + 1;                 // nothing could move and the new item is blocked too
        _count++;
        _tailPos = 0;
        _posCacheValid = false;
        _version++;
        return true;
    }

    public bool FrontReady => _count > 0 && _gap[_head] == 0;

    public ItemType TakeFront()
    {
        ItemType item = _item[_head];
        int behindGap = _count > 1 ? _gap[Slot(1)] : 0;
        _head = (_head + 1) % _gap.Length;
        _count--;
        if (_count > 0)
            _gap[_head] = behindGap;                    // the new front's distance to the end: 0 + the gap it had
        _firstMovable = 0;                              // that gap is at least one spacing: the new front can move (or none left)
        _movedFrom = Math.Max(0, _movedFrom - 1);
        _movedEnd = Math.Max(0, _movedEnd - 1);
        if (_count == 0)
            _tailPos = 0;
        _posCacheValid = false;
        _version++;
        return item;
    }

    public void Tick()
    {
        _movedFrom = _firstMovable;
        _movedEnd = _count;
        if (_firstMovable >= _count)
            return;                                     // backed up: nothing moves, nothing to do

        // The front-most movable item moves as far as it can (at most Speed).
        int k = _firstMovable;
        int minGap = k == 0 ? 0 : Spacing;
        int slot = Slot(k);
        int moved = Math.Min(Speed, _gap[slot] - minGap);
        _gap[slot] -= moved;

        // Items behind follow. While the one ahead moved less than Speed they close up to it; once one moves the full Speed,
        // every item behind it does too and their gaps do not change, so the loop stops there.
        int j = k + 1;
        while (j < _count && moved < Speed)
        {
            int s = Slot(j);
            int room = _gap[s] + moved - Spacing;
            int step = Math.Min(Speed, room);
            _gap[s] = _gap[s] + moved - step;
            moved = step;
            j++;
        }
        _tailPos += moved;                              // the last item moved by the last step (Speed if the loop stopped early)

        // The next movable item: the first one, from k on, that still has room in front of it.
        int next = k;
        while (next < _count && _gap[Slot(next)] <= (next == 0 ? 0 : Spacing))
            next++;
        _firstMovable = next;
        _posCacheValid = false;
        _version++;
    }

    public void AddToHash(ref ulong hash)
    {
        Hash.Add(ref hash, Id);
        Hash.Add(ref hash, _count);
        for (int i = 0; i < _count; i++)
        {
            Hash.Add(ref hash, PositionAt(i));
            Hash.Add(ref hash, (int)ItemAt(i));
        }
    }

    private int Slot(int index)
    {
        int slot = _head + index;
        return slot >= _gap.Length ? slot - _gap.Length : slot;
    }

    private void Grow()
    {
        var gap = new int[_gap.Length * 2];
        var item = new ItemType[_gap.Length * 2];
        for (int i = 0; i < _count; i++)
        {
            gap[i] = _gap[Slot(i)];
            item[i] = _item[Slot(i)];
        }
        _gap = gap;
        _item = item;
        _head = 0;
    }

    private void RebuildPositions()
    {
        if (_posCache.Length < _count)
            _posCache = new int[Math.Max(_count, _posCache.Length * 2)];
        int pos = Length;
        for (int i = 0; i < _count; i++)
        {
            pos -= _gap[Slot(i)];
            _posCache[i] = pos;
        }
        _posCacheValid = true;
    }
}

public static class Hash
{
    public const ulong Start = 14695981039346656037UL;   // FNV-1a
    public static void Add(ref ulong hash, long value)
    {
        for (int b = 0; b < 8; b++)
        {
            hash ^= (byte)(value >> (b * 8));
            hash *= 1099511628211UL;
        }
    }
}
