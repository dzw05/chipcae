// Private product Reader implementation. Included inside product.cpp's namespace;
// no solver or public contract is extended by this parser-only prototype.
std::string native_id(Reader& in) {
    std::string id(in.token());
    require(!id.empty(), "invalid source id");
    for (unsigned char c : id)
        require(std::isalnum(c) || c == '_' || c == '-' || c == '.', "invalid source id");
    return id;
}

constexpr std::array<std::string_view, 6> native_faces = {
    "xmin", "xmax", "ymin", "ymax", "zmin", "zmax"};
int native_face(Reader& in) {
    auto word = in.token();
    auto face = std::find(native_faces.begin(), native_faces.end(), word);
    require(face != native_faces.end(), "invalid face");
    return int(face - native_faces.begin());
}

void native_boundaries(Reader& in, Frame& f, Problem& p) {
    const std::string mode(in.token());
    require(mode == "legacy" || mode == "explicit6", "invalid boundary mode");
    f.native.explicit6 = mode == "explicit6";
    if (!f.native.explicit6) {
        p.bottom_K = in.number<double>();
        p.ambient_K = in.number<double>();
        p.h = in.number<double>();
        require(p.bottom_K > 0 && p.ambient_K > 0 && p.h > 0, "invalid legacy boundary");
        f.native.boundaries[4] = {"fixed", p.bottom_K, 0};
        f.native.boundaries[5] = {"convective", p.ambient_K, p.h};
        f.boundary = {p.bottom_K, p.ambient_K, p.h};
        return;
    }
    bool anchored = false;
    for (int face = 0; face < 6; ++face) {
        require(native_face(in) == face, "invalid boundary face order");
        auto& b = f.native.boundaries[std::size_t(face)];
        b.kind = in.token();
        require(b.kind == "adiabatic" || b.kind == "fixed" || b.kind == "convective",
                "invalid boundary kind");
        if (b.kind != "adiabatic") {
            b.temperature_K = in.number<double>();
            require(b.temperature_K > 0, "invalid boundary temperature");
            anchored = true;
        }
        if (b.kind == "convective") {
            b.h = in.number<double>();
            require(b.h > 0, "invalid boundary h");
        }
    }
    require(anchored, "all adiabatic boundaries");
}

void validate_native_sources(const Frame& f) {
    std::size_t remaining = 25000000;
    auto intersections = [&](const Source& s, int face) {
        std::size_t count = 1;
        for (int d = 0; d < 3; ++d) {
            if (face >= 0 && d == face / 2)
                continue;
            const auto& axis = f.axis[d];
            auto begin = std::upper_bound(axis.begin(), axis.end(), s.lo[d]) - 1;
            auto end = std::lower_bound(axis.begin(), axis.end(), s.hi[d]);
            auto n = std::size_t(end - begin);
            require(n > 0 && count <= remaining / n, "too many source intersections");
            count *= n;
        }
        remaining -= count;
    };
    for (const auto& source : f.native.volumes) {
        require(f.dies.contains(source.target_die_id), "unknown target die id");
        const auto& s = source.region;
        double volume = 1;
        for (int d = 0; d < 3; ++d) {
            require(s.lo[d] >= f.axis[d].front() && s.hi[d] <= f.axis[d].back() &&
                        s.lo[d] < s.hi[d],
                    "source must have positive volume inside the domain");
            volume *= s.hi[d] - s.lo[d];
        }
        const double density = s.watts / volume;
        require(s.watts >= 0 && std::isfinite(density) && (s.watts == 0 || density > 0),
                "invalid power or volume");
        intersections(s, -1);
    }
    using Rectangle = std::tuple<std::string, int, Triple, Triple>;
    std::set<Rectangle> rectangles;
    for (const auto& source : f.native.surfaces) {
        auto target = f.dies.find(source.target_die_id);
        require(target != f.dies.end(), "unknown target die id");
        const auto& die = target->second;
        const auto& s = source.region;
        const int normal = source.face / 2;
        double area = 1;
        for (int d = 0; d < 3; ++d) {
            const auto& axis = f.axis[d];
            if (d == normal) {
                // Exact input geometry: never snap to a nearby grid or die face.
                const auto plane = axis[source.face % 2 ? die.hi[d] : die.lo[d]];
                require(s.lo[d] == s.hi[d] && s.lo[d] == plane,
                        "surface must match target die face");
            } else {
                require(s.lo[d] >= axis[die.lo[d]] && s.hi[d] <= axis[die.hi[d]] &&
                            s.lo[d] < s.hi[d],
                        "invalid surface tangential bounds");
                area *= s.hi[d] - s.lo[d];
            }
        }
        require(area > 0 && std::isfinite(area) && s.watts > 0 && std::isfinite(s.watts / area) &&
                    s.watts / area > 0,
                "invalid surface power or area");
        require(rectangles.emplace(source.target_die_id, source.face, s.lo, s.hi).second,
                "duplicate surface rectangle");
        intersections(s, source.face);
    }
}

// Optional explicit6 signoff inventory, keyed by existing die ID. Physical metres,
// strict interior mapping, and an external receipt identifier; never infer a midpoint.
void read_report_points(Reader& in,
                        Frame& f,
                        const char* missing = "missing report point inventory") {
    require(in.token() == "report_points", missing);
    auto count = in.index();
    require(count <= f.dies.size(), "too many report points");
    in.available(5 * count);
    std::string previous;
    while (count--) {
        auto id = native_id(in);
        require(previous.empty() || previous < id, "report points must be ordered and unique");
        previous = id;
        require(f.dies.contains(id), "unknown report point die");
        ReportPoint point{in.triple(), std::string(in.token())};
        require(!point.provenance.empty(), "empty receipt id");
        auto cell = f.cell_at(f.dies.at(id), point.physical, true);
        require(cell && *cell == f.dies.at(id).report, "report point/cell mismatch or grid face");
        require(f.report_points.emplace(id, std::move(point)).second, "duplicate report point");
    }
}

Problem problem_v2(Reader& in, Frame& f, std::size_t max_cells) {
    // Keep v1's parser separate and unchanged; validate the same mapping contract.
    const std::string kind(in.token());
    require(kind == "diag3" || kind == "scalar", "UNSUPPORTED mapping kind");
    Tensor tensor = kind == "scalar" ? Tensor::scalar : Tensor::diag3;
    auto n = in.index();
    require(n > 0 && n <= max_cells, "invalid material count");
    in.available(3 * n + 2 * f.cells() + 1);
    std::vector<Triple> materials(n);
    for (auto& k : materials)
        k = in.triple();
    std::vector<std::uint32_t> ids(f.cells());
    for (auto& id : ids)
        id = in.number<std::uint32_t>();
    auto warning = in.index();
    std::vector<std::uint8_t> direction(f.cells());
    for (auto& flag : direction)
        flag = in.number<std::uint8_t>();
    auto mapped = mapped_problem(
        tensor, f.axis[0], f.axis[1], f.axis[2], materials, ids, direction, warning, max_cells);
    if (!mapped)
        throw std::invalid_argument(mapped.error().reason);
    if (warning)
        std::cerr << "方向性未表达、需局部精算或升级 direction_count=" << warning << '\n';
    auto p = std::move(mapped.value());
    native_boundaries(in, f, p);
    require(!f.native.compat_srcgeom || f.native.explicit6,
            "native compatibility requires v2 explicit6");
    std::set<std::string> source_ids;
    auto read_sources = [&](bool surface) {
        auto count = in.index();
        require(count <= max_sources - source_ids.size(), "too many sources");
        in.available((surface ? 10 : 9) * count);
        auto& inventory = surface ? f.native.surfaces : f.native.volumes;
        inventory.reserve(count);
        while (count--) {
            NativeSource s;
            s.id = native_id(in);
            require(source_ids.insert(s.id).second, "duplicate source id");
            s.target_die_id = native_id(in);
            if (surface)
                s.face = native_face(in);
            s.region = {in.triple(), in.triple(), in.number<double>()};
            if (!surface)
                p.sources.push_back(s.region);
            inventory.push_back(std::move(s));
        }
    };
    read_sources(false);
    read_sources(true);
    f.direction_count = warning;
    read_dies(in, f, p.direction);
    if (!in.eof()) {
        require(f.native.explicit6 && f.native.compat_srcgeom, "trailing data");
        require(in.token() == "srcgeom/1", "unknown input compatibility segment");
        read_report_points(in, f, "trailing data");
        require(in.token() == "end", "missing report point end");
    }
    in.finish();
    f.native.source_geometry = f.native.explicit6 && f.native.compat_srcgeom;
    validate_native_sources(f);
    return p;
}
