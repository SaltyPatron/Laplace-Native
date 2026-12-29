// The C# binding checked against Laplace-Native itself:
//   AbiCheck C-LAYOUT.json   every struct's size and field offsets equal C's (abi.g.c prints them), then calls through
//                            the library: identity, composition, JSON, hexadecimal.
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using Laplace.Native;

unsafe
{
    int failures = 0;
    void Check(bool ok, string what) { if (!ok) { failures++; Console.Error.WriteLine("FAIL " + what); } }

    var c = JsonSerializer.Deserialize<Dictionary<string, long>>(File.ReadAllText(args[0]))!;
    var cs = LaplaceNativeAbi.Layout();
    foreach (var (key, value) in c)
        Check(cs.TryGetValue(key, out var v) && v == value, $"{key}: C {value}, C# {(cs.TryGetValue(key, out var w) ? w : -1)}");
    Check(cs.Count == c.Count, $"{cs.Count} C# entries, {c.Count} C");

    // A text's flat ID is the composition of its codepoints' IDs: two ways through the library, one answer.
    lp_id a, b, ab, flat;
    LaplaceNative.lp_id_codepoint('a', &a);
    LaplaceNative.lp_id_codepoint('b', &b);
    lp_id* pair = stackalloc lp_id[2]; pair[0] = a; pair[1] = b;
    LaplaceNative.lp_id_compose(pair, 2, &ab);
    var text = "ab"u8;
    fixed (byte* s = text) Check(LaplaceNative.lp_id_codepoints_utf8(s, (nuint)text.Length, &flat), "lp_id_codepoints_utf8");
    Check(new ReadOnlySpan<byte>(ab.b, 16).SequenceEqual(new ReadOnlySpan<byte>(flat.b, 16)), "compose(a, b) == codepoints(\"ab\")");

    // Hexadecimal of the ID, through lp_hex.
    byte* hex = stackalloc byte[33];
    LaplaceNative.lp_hex(&ab, 16, hex);
    var h = Encoding.ASCII.GetString(hex, 32);
    Check(h.Length == 32 && h.All(Uri.IsHexDigit), "lp_hex: " + h);

    lp_id digest;
    Check(LaplaceNative.lp_blake3_128(null, 0, &digest), "empty raw input");
    LaplaceNative.lp_hex(&digest, 16, hex);
    Check(Encoding.ASCII.GetString(hex, 32) == "af1349b9f5f9a1a6a0404dea36dcc949", "empty BLAKE3-128");
    fixed (byte* bytes = "abc"u8)
        Check(LaplaceNative.lp_blake3_128(bytes, 3, &digest), "nonempty raw input");
    LaplaceNative.lp_hex(&digest, 16, hex);
    Check(Encoding.ASCII.GetString(hex, 32) == "6437b3ac38465133ffb63b75273a8db5", "abc BLAKE3-128");

    var t0 = LaplaceNative.lp_tier0_map(null);
    var flags = LaplaceNative.lp_flags_map(null);
    var highway = LaplaceNative.lp_highway_map(null);
    Check(t0 != null && flags != null && highway != null, "map tier0, flags and highway ROMs");
    if (t0 != null)
    {
        var atom = LaplaceNative.lp_tier0_at(t0, 'a');
        Check(atom != null && LaplaceNative.lp_tier0_codepoint(t0, &a) == 'a', "scalar crosswalk");
        var reader = LaplaceNative.lp_text_new(t0);
        Check(reader != null, "ICU context");
        if (reader != null)
        {
            try
            {
                fixed (byte* input = "ab 犬"u8)
                {
                    var value = LaplaceNative.lp_text_decompose(reader, input, 6, null, null);
                    lp_text_span* spans = stackalloc lp_text_span[3];
                    nuint count;
                    lp_id root;
                    Check(LaplaceNative.lp_text_segment_batch(reader, input, 6, spans, 3, &count, &root)
                          && count == 3 && new ReadOnlySpan<byte>(root.b, 16).SequenceEqual(new ReadOnlySpan<byte>(value.id.b, 16))
                          && spans[0].offset == 0 && spans[0].length == 2
                          && spans[1].offset == 2 && spans[1].length == 1
                          && spans[2].offset == 3 && spans[2].length == 3
                          && LaplaceNative.lp_tier0_codepoint(t0, &spans[2].id) == 0x72ac, "ordered UTF-8 segment handles");
                }
            }
            finally { LaplaceNative.lp_text_free(reader); }
        }
    }
    if (flags != null)
        Check(LaplaceNative.lp_is_separator_cp(flags, ' ') && !LaplaceNative.lp_is_separator_cp(flags, 'a'), "Unicode flags");
    if (highway != null)
    {
        fixed (byte* upos = "upos\0"u8, brown = "brown\0"u8)
        {
            var list = LaplaceNative.lp_highway_list(highway, upos);
            var noun = list == null ? null : LaplaceNative.lp_highway_at(highway, list, 7);
            lp_edge* edges;
            Check(noun != null && LaplaceNative.lp_highway_slot(highway, list, &noun->id) == 7
                  && LaplaceNative.lp_highway_edges(highway, upos, 7, brown, &edges) == 52
                  && edges != null && edges[0].from == 7, "highway list, slot and crosswalk");
        }
        fixed (byte* phase = "chess_phase\0"u8, domain = "math_domain\0"u8)
        {
            var chess = LaplaceNative.lp_highway_bank(highway, phase);
            var math = LaplaceNative.lp_highway_bank(highway, domain);
            lp_mask256 mask = default;
            Check(chess != null && math != null && LaplaceNative.lp_mask256_put(&mask, chess, 0)
                  && LaplaceNative.lp_mask256_put(&mask, math, 0)
                  && LaplaceNative.lp_mask256_get(&mask, chess) == 0 && mask.w[1] == 1 && mask.w[3] == (1UL << 24)
                  && LaplaceNative.lp_mask256_clear(&mask, chess) && mask.w[1] == 0
                  && LaplaceNative.lp_mask256_has(&mask, math, 0), "high-word flags and enum banks");
        }
    }

    lp_coord* coords = stackalloc lp_coord[2];
    coords[0] = coords[1] = default;
    coords[0].m[0] = -5;
    coords[1].m[0] = 2;
    lp_coord centroid;
    LaplaceNative.lp_coord_centroid(coords, 2, &centroid);
    ulong curve = LaplaceNative.lp_hilbert4(&centroid);
    Check(centroid.m[0] == -1 && LaplaceNative.lp_hilbert_key(curve) == unchecked((long)(curve ^ (1UL << 63))),
          "integer mean and signed Hilbert key");

    ulong metadata = 3 | (1UL << 30) | (2UL << 33) | (12345UL << 35);
    uint spare = 0xabcde11;
    byte* path = stackalloc byte[37];
    lp_vertex vertex;
    Check(LaplaceNative.lp_ewkb_runs_spare(&ab, &metadata, &spare, 1, path, 37) == 37
          && LaplaceNative.lp_path_vertices(path, 37, &vertex, 1) == 1
          && new ReadOnlySpan<byte>(vertex.id.b, 16).SequenceEqual(new ReadOnlySpan<byte>(ab.b, 16))
          && vertex.run == 3 && vertex.said == 1 && vertex.outcome == 2 && vertex.position == 12345
          && vertex.spare == spare, "EWKB identity, multiplicity, testimony and spare bits");

    // JSON: a member read through the one reader.
    var doc = "{\"name\":\"Holmes\",\"n\":221}"u8;
    fixed (byte* d = doc)
    {
        void* j = LaplaceNative.lp_json_parse(d, (nuint)doc.Length);
        Check(j != null, "lp_json_parse");
        long n;
        fixed (byte* key = "n\0"u8) Check(LaplaceNative.lp_json_integer(j, LaplaceNative.lp_json_get(j, 0, key), &n) && n == 221, "lp_json_integer");
        LaplaceNative.lp_json_free(j);
    }

    // Envelope, decimal, tensor, and scoped consensus (#1708, #1709).
    var envFast = LaplaceNative.lp_envelope_preset((int)LaplaceNative.LP_ENVELOPE_FAST);
    Check(envFast.max_db_probes == 8 && envFast.max_hops == 2, "lp_envelope_preset");
    var wt = LaplaceNative.lp_work_weights_default();
    lp_work_counters wc = default;
    wc.db_probes = 2; wc.rows_scanned = 100;
    Check(LaplaceNative.lp_work_check(&envFast, &wc) && LaplaceNative.lp_work_actual_us(&wc, &wt) > 0, "lp_work_check");

    byte* dbuf = stackalloc byte[32];
    nuint dn = LaplaceNative.lp_decimal_u64(255, dbuf, 32);
    Check(dn == 3 && dbuf[0] == (byte)'2' && dbuf[1] == (byte)'5' && dbuf[2] == (byte)'5', "lp_decimal_u64");

    fixed (byte* dtName = "Q4_K\0"u8)
        Check(LaplaceNative.lp_dtype_from_name(dtName) == LaplaceNative.LP_DTYPE_Q4_K, "lp_dtype_from_name Q4_K");

    double* weights = stackalloc double[2]; weights[0] = 1.0; weights[1] = 3.0;
    int* bp = stackalloc int[2];
    Check(LaplaceNative.lp_fisher_shares_bp(weights, null, 2, bp) && bp[0] == 2500 && bp[1] == 7500, "lp_fisher_shares_bp");

    // Verify every generated P/Invoke method on LaplaceNative actually resolves in the shared library (zero missing exports).
    nint lib = NativeLibrary.Load(LaplaceNative.Library, typeof(LaplaceNative).Assembly, null);
    int exportCount = 0;
    foreach (var m in typeof(LaplaceNative).GetMethods(BindingFlags.Public | BindingFlags.Static | BindingFlags.DeclaredOnly))
    {
        if (m.IsSpecialName) continue;
        exportCount++;
        Check(NativeLibrary.TryGetExport(lib, m.Name, out var sym) && sym != nint.Zero, $"export present in laplace shared lib: {m.Name}");
    }
    Check(exportCount > 0, "LaplaceNative declares exported methods");
    NativeLibrary.Free(lib);

    Console.WriteLine(failures == 0 ? $"csharp abi: {c.Count} layouts, {exportCount} exports, and the calls agree with C" : $"csharp abi: FAILED {failures}");
    return failures == 0 ? 0 : 1;
}
