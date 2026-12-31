/* Included in the same translation unit as the dense reference to keep
 * Eigen's packet width, reduction order and canonical signs identical. */
using Sparse = Eigen::SparseMatrix<double, Eigen::RowMajor, Eigen::Index>;
using Factor = Eigen::SimplicialLDLT<Sparse>;
using Vector = Eigen::VectorXd;
using Index = Eigen::Index;

/* Apply P (L + shift I)^-1 P. P removes the degree mode and every mode
 * already emitted. Both projections are needed for a symmetric operator.
 * Reuse the factorization and scratch vectors for every Lanczos product. */
struct InverseModes {
    using Scalar = double;
    const Factor &factor;
    const Mat &basis;
    Index used;
    mutable Vector rhs, coefficients;
    Index rows() const { return basis.rows(); }
    Index cols() const { return rows(); }
    template<class V> void project(V &v) const {
        coefficients.head(used).noalias() = basis.leftCols(used).transpose() * v;
        v.noalias() -= basis.leftCols(used) * coefficients.head(used);
    }
    void perform_op(const double *x, double *y) const {
        rhs = Eigen::Map<const Vector>(x,rows());
        project(rhs);
        Eigen::Map<Vector> result(y,rows());
        result = factor.solve(rhs);
        project(result);
    }
};

/* Each connected component contributes an exact zero mode. A weighted
 * Helmert basis keeps the global sqrt(D) direction first, then contrasts
 * each new component with its predecessors. No numerical gap threshold. */
static Index null_modes(const Vector &s, const lp_affinity_edge *edges,
                        size_t count, Mat &F) {
    const Index n=s.size();
    std::vector<Index> parent((size_t)n);
    std::iota(parent.begin(),parent.end(),Index(0));
    auto root=[&](Index i) {
        while (parent[i]!=i) {
            parent[i]=parent[parent[i]];
            i=parent[i];
        }
        return i;
    };
    for (size_t j=0;j<count;j++) {
        Index a=root(edges[j].a),b=root(edges[j].b);
        if (a!=b) parent[std::max(a,b)]=std::min(a,b);
    }
    const Vector degree_root=s.cwiseInverse();
    F.col(0)=degree_root.normalized();
    Vector mass=Vector::Zero(n);
    for (Index i=0;i<n;i++) {
        parent[i]=root(i);
        mass[parent[i]]+=degree_root[i]*degree_root[i];
    }
    double prior=mass[0];
    Index p=1;
    for (Index r=1;r<n && p<F.cols();r++) {
        if (parent[r]!=r) continue;
        const double total=prior+mass[r];
        const double a=std::sqrt((mass[r]/total)/prior);
        const double b=-std::sqrt((prior/total)/mass[r]);
        for (Index i=0;i<n;i++)
            F(i,p)=degree_root[i]*(parent[i]<r ? a : parent[i]==r ? b : 0);
        prior=total;
        p++;
    }
    return p;
}

static int sparse_modes(const Sparse &L, const Vector &s,
                        const lp_affinity_edge *edges, size_t count,
                        Index k, double *Y, double *lambda) {
    const Index n=L.rows();
    /* Shift only the solve, never the graph or the reported eigenvalues.
     * The normalized spectrum is in [0,2]. sqrt(epsilon) separates zero
     * from roundoff and preserves ordering under x -> 1/(x+shift). */
    Mat F(n,k+1);
    const Index first=null_modes(s,edges,count,F);
    /* When the Krylov workspace already spans the entire operator,
     * diagonalize the full orthogonal complement. A single start vector
     * cannot span an exactly repeated eigenvalue on its own. */
    constexpr Index krylov_width=20;
    const bool full=n<=krylov_width;
    Factor factor;
    if (first<=k && full) {
        Eigen::HouseholderQR<Mat> qr(F.leftCols(first));
        const Mat Q=qr.householderQ()*Mat::Identity(n,n).rightCols(n-first);
        const Mat projected=Q.transpose()*(L*Q);
        Eigen::SelfAdjointEigenSolver<Mat> solver(projected);
        if (solver.info()!=Eigen::Success) return -3;
        F.rightCols(k+1-first).noalias()=Q*solver.eigenvectors().leftCols(k+1-first);
    } else if (first<=k) {
        factor.setShift(std::sqrt(std::numeric_limits<double>::epsilon()));
        factor.compute(L);
        if (factor.info()!=Eigen::Success || !(factor.vectorD().minCoeff()>0)) return -3;
    }
    InverseModes op{factor,F,1,Vector(n),Vector(k+1)};
    Vector ev=Vector::Zero(k);
    for (Index p=first;p<=k;p++) {
        auto v=F.col(p);
        if (!full) {
            op.used=p;
            const Index ncv=std::min<Index>(n-p,krylov_width);
            Spectra::SymEigsSolver<InverseModes> eigs(op,1,ncv);
            eigs.init();
            eigs.compute(Spectra::SortRule::LargestAlge,10000,1e-12);
            if (eigs.info()!=Spectra::CompInfo::Successful) return -3;
            /* A small relative Ritz residual in inverse space can still
             * contain high-frequency error on weakly connected graphs. */
            const Vector ritz=eigs.eigenvectors().col(0);
            op.perform_op(ritz.data(),v.data());
            v.normalize();
        }
        /* Evaluate the Rayleigh quotient as the sum of edge energies.
         * This avoids subtracting the shift for nearly disconnected
         * graphs. Check the residual on the original full operator. */
        const Vector f=v.cwiseProduct(s);
        double energy=0;
        for (size_t j=0;j<count;j++) {
            const auto &e=edges[j];
            const double d=f[e.a]-f[e.b];
            energy+=e.weight*d*d;
        }
        if (!(v.squaredNorm()>0) || !std::isfinite(energy) ||
            !((L*v-energy*v).norm()<=1e-10)) return -3;
        ev[p-1]=energy;
    }
    std::vector<Index> order((size_t)k);
    std::iota(order.begin(),order.end(),Index(0));
    std::sort(order.begin(),order.end(),[&](Index a,Index b){return ev[a]<ev[b] || (ev[a]==ev[b] && a<b);});
    Eigen::Map<RowMat> out(Y,n,k);
    for (Index j=0;j<k;j++) {
        const Index p=order[(size_t)j];
        out.col(j)=F.col(p+1).cwiseProduct(s);
        canon(out.col(j));
        if (lambda) lambda[j]=ev[p];
    }
    return 0;
}
