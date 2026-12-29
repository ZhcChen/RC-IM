import org.gradle.api.Action
import org.gradle.api.artifacts.repositories.ArtifactRepository
import org.gradle.api.artifacts.repositories.MavenArtifactRepository
import org.gradle.api.initialization.Settings
import org.gradle.api.invocation.Gradle
import org.gradle.api.Task

val allowedAndroidDependencyRepositoryHosts = setOf(
    "dl.google.com",
    "repo.maven.apache.org",
    "jitpack.io",
)

val androidDependencyRepositories = dependencyResolutionManagement.repositories

fun verifyAndroidDependencyRepositories(repositories: List<ArtifactRepository>) {
    for (repository in repositories) {
        val maven = repository as? MavenArtifactRepository
            ?: error("Android release dependencies must use allow-listed HTTPS Maven repositories: ${repository.name}")
        val uri = maven.url
        require(uri.scheme == "https" && uri.host in allowedAndroidDependencyRepositoryHosts &&
            (uri.port == -1 || uri.port == 443) && uri.userInfo == null && uri.query == null && uri.fragment == null) {
            "Android release dependency repository is not allow-listed: ${maven.name} ($uri)"
        }
        require(maven.artifactUrls.isEmpty()) {
            "Android release dependency repositories cannot declare additional artifact URLs: ${maven.name}"
        }
    }
}

gradle.projectsEvaluated(object : Action<Gradle> {
    override fun execute(gradle: Gradle) {
        val resolverTasks = gradle.rootProject.allprojects.mapNotNull { project ->
            project.tasks.findByName("resolveLocalAarDependencySet")
        }
        require(resolverTasks.size == 1) { "Expected exactly one Android local AAR resolver task" }
        resolverTasks.single().doFirst(object : Action<Task> {
            override fun execute(task: Task) {
                verifyAndroidDependencyRepositories(androidDependencyRepositories.toList())
            }
        })
    }
})
