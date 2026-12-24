#include "gpu/occlusionquery.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/gl/gl.hpp"

namespace sponge::gpu {

OcclusionQueries::OcclusionQueries(const size_t count) : ids(count, 0) {
    if (count == 0) {
        return;
    }
    glCreateQueries(GL_ANY_SAMPLES_PASSED, static_cast<GLsizei>(count),
                    ids.data());
}

OcclusionQueries::~OcclusionQueries() {
    if (!ids.empty()) {
        destroyLater(ObjectKind::Query, ids);
    }
}

void OcclusionQueries::begin(const size_t index) const {
    glBeginQuery(GL_ANY_SAMPLES_PASSED, ids[index]);
}

void OcclusionQueries::end() const {
    glEndQuery(GL_ANY_SAMPLES_PASSED);
}

QueryResult OcclusionQueries::result(const size_t index) const {
    GLuint available = 0;
    glGetQueryObjectuiv(ids[index], GL_QUERY_RESULT_AVAILABLE, &available);
    if (available == GL_FALSE) {
        return QueryResult::NotReady;
    }
    GLuint anyPassed = 0;
    glGetQueryObjectuiv(ids[index], GL_QUERY_RESULT, &anyPassed);
    return anyPassed != 0U ? QueryResult::Visible : QueryResult::Hidden;
}

}  // namespace sponge::gpu
