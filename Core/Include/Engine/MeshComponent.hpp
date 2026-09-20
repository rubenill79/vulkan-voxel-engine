#pragma once

#include <memory>
#include <utility>

#include "Engine/Entity.hpp"
#include "Engine/Material.hpp"
#include "Engine/Mesh.hpp"

/**
 * @brief Marks an entity as drawable: a mesh drawn with a material at the entity's transform.
 */
class MeshComponent final : public Component {
public:
  /**
   * @brief Create a mesh component.
   * @param mesh The mesh to draw.
   * @param material The material to draw it with.
   */
  MeshComponent(std::shared_ptr<Mesh const> mesh, std::shared_ptr<Material const> material)
      : mesh(std::move(mesh)), material(std::move(material)) {}

  /**
   * @brief Set the mesh to draw.
   * @param newMesh The mesh.
   */
  void setMesh(std::shared_ptr<Mesh const> newMesh) { mesh = std::move(newMesh); }

  /**
   * @brief Set the material to draw the mesh with.
   * @param newMaterial The material.
   */
  void setMaterial(std::shared_ptr<Material const> newMaterial) { material = std::move(newMaterial); }

  /**
   * @brief Get the mesh.
   * @return The mesh.
   */
  std::shared_ptr<Mesh const> const &getMesh() const { return mesh; }

  /**
   * @brief Get the material.
   * @return The material.
   */
  std::shared_ptr<Material const> const &getMaterial() const { return material; }

  /**
   * @brief Set whether the mesh casts shadows (it does by default).
   * @param casts True if it should.
   */
  void setCastsShadow(bool casts) { castsShadow = casts; }

  /**
   * @brief Check whether the mesh casts shadows.
   * @return True if it does.
   */
  bool getCastsShadow() const { return castsShadow; }

private:
  std::shared_ptr<Mesh const> mesh;
  std::shared_ptr<Material const> material;
  bool castsShadow = true;
};
